#include "StagedDecoding.h"

#include "assert/advanced_assert.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <expected>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

using namespace VideoDecoding;

namespace {

using Clock = std::chrono::steady_clock;

double msBetween(Clock::time_point from, Clock::time_point to)
{
	return std::chrono::duration<double, std::milli>(to - from).count();
}

struct ReadBundle
{
	PacketBundle bundle;
	DecoderRoute route;
};

// The read stage: readPackets and the route, timed into result. Empty on failure, which result then holds.
std::optional<ReadBundle> readStage(const StagedRequest& request, StagedResult& result)
{
	const Clock::time_point start = Clock::now();
	std::expected<PacketBundle, DecodedFrame> bundle = readPackets(request.path, request.position, request.times);
	if (!bundle)
	{
		result.failure = std::move(bundle.error());
		result.readMs = result.totalMs = msBetween(start, Clock::now());
		return std::nullopt;
	}
	const DecoderRoute route = request.softwareOnly ? DecoderRoute::SoftwareOnly : decoderRoute(*bundle);
	result.readMs = msBetween(start, Clock::now());
	return ReadBundle{ std::move(*bundle), route };
}

// The non-empty parts: a kind with no decoder for the codec names none
QString joined(const QString& earlier, const QString& later, const QString& separator)
{
	return earlier.isEmpty() ? later : later.isEmpty() ? earlier : earlier + separator + later;
}

// decodePackets's frames and failure added to result's. False when the frames left are to decode in software: the hardware failed in its decoder,
// and the route allows software.
bool takeDecoded(DecodedPackets decoded, DecoderKind kind, DecoderRoute route, StagedResult& result)
{
	std::ranges::move(decoded.frames, std::back_inserter(result.frames));
	if (decoded.failure.error.isEmpty())
	{
		result.failure = {};
		return true;
	}
	// The hardware's failure stays, joined with the software's if that fails too
	const DecodedFrame earlier = std::move(result.failure);
	result.failure = std::move(decoded.failure);
	result.failure.decoder = joined(earlier.decoder, result.failure.decoder, QStringLiteral(", then "));
	result.failure.error = joined(earlier.error, result.failure.error, QStringLiteral("; then "));
	if (kind == DecoderKind::Hardware && decoded.otherKindMayDecode && route != DecoderRoute::HardwareOnly)
		return false;
	result.frames.clear();
	return true;
}

// A request's bundle on its way through the decode queues
struct QueuedBundle
{
	size_t request = 0;
	PacketBundle bundle;
	DecoderRoute route = DecoderRoute::Either;
	Clock::time_point readStart;
	Clock::time_point queued;
};

class Dispatcher
{
public:
	Dispatcher(std::span<const StagedRequest> requests, const StagedThreads& threads) : _requests{ requests }, _threads{ threads }, _results(requests.size()) {}

	[[nodiscard]] std::vector<StagedResult> run()
	{
		{
			std::vector<std::jthread> workers;
			for (int i = 0; i < _threads.io; ++i)
				workers.emplace_back([this] { readBundles(); });
			for (int i = 0; i < _threads.gpu; ++i)
				workers.emplace_back([this] { decodeBundles(DecoderKind::Hardware); });
			for (int i = 0; i < _threads.cpu; ++i)
				workers.emplace_back([this] { decodeBundles(DecoderKind::Software); });
		}
		return std::move(_results);
	}

private:
	// Read: its place among the waiting bundles was reserved before the read. BackFromHardware: it waits again, ahead of the bundles not started.
	enum class Arrival { Read, BackFromHardware };

	void readBundles();
	void decodeBundles(DecoderKind kind);
	void queue(QueuedBundle bundle, Arrival arrival);
	void complete();

	const std::span<const StagedRequest> _requests;
	const StagedThreads _threads;
	// Each written only by the thread that holds its request: an I/O thread, then the decode thread that took the bundle
	std::vector<StagedResult> _results;
	std::atomic<size_t> _nextRequest = 0;

	std::mutex _mutex; // guards the members below
	std::condition_variable _hardwareWork, _softwareWork, _readSpace;
	std::deque<QueuedBundle> _forHardware, _forSoftware, _either;
	size_t _waitingBundles = 0; // being read or in a queue
	size_t _completed = 0;      // the decode threads end once every request completed
};

void Dispatcher::readBundles()
{
	for (size_t index = _nextRequest++; index < _requests.size(); index = _nextRequest++)
	{
		{
			std::unique_lock lock{ _mutex };
			_readSpace.wait(lock, [this] { return _waitingBundles < _threads.maxWaitingBundles; });
			++_waitingBundles;
		}
		StagedResult& result = _results[index];
		const Clock::time_point start = Clock::now();
		std::optional<ReadBundle> read = readStage(_requests[index], result);
		if (!read)
		{
			{
				const std::scoped_lock lock{ _mutex };
				--_waitingBundles;
			}
			_readSpace.notify_one();
			complete();
			continue;
		}
		queue({ .request = index, .bundle{ std::move(read->bundle) }, .route = read->route, .readStart = start, .queued = Clock::now() }, Arrival::Read);
	}
}

void Dispatcher::decodeBundles(DecoderKind kind)
{
	const bool hardware = kind == DecoderKind::Hardware;
	std::deque<QueuedBundle>& own = hardware ? _forHardware : _forSoftware;
	std::condition_variable& work = hardware ? _hardwareWork : _softwareWork;
	for (;;)
	{
		std::optional<QueuedBundle> item;
		{
			std::unique_lock lock{ _mutex };
			work.wait(lock, [&] { return !own.empty() || !_either.empty() || _completed == _requests.size(); });
			std::deque<QueuedBundle>& taken = !own.empty() ? own : _either;
			if (taken.empty())
				return;
			item.emplace(std::move(taken.front()));
			taken.pop_front();
			--_waitingBundles;
		}
		_readSpace.notify_one();

		StagedResult& result = _results[item->request];
		const Clock::time_point start = Clock::now();
		result.waitMs += msBetween(item->queued, start);
		const bool done = takeDecoded(decodePackets(item->bundle, result.frames.size(), _requests[item->request].box, kind), kind, item->route, result);
		const Clock::time_point end = Clock::now();
		result.decodeMs += msBetween(start, end);
		if (!done)
		{
			item->queued = end;
			queue(std::move(*item), Arrival::BackFromHardware);
			continue;
		}
		result.totalMs = msBetween(item->readStart, end);
		complete();
	}
}

void Dispatcher::queue(QueuedBundle bundle, Arrival arrival)
{
	const DecoderRoute route = arrival == Arrival::BackFromHardware ? DecoderRoute::SoftwareOnly : bundle.route;
	const bool hardwareTakes = route != DecoderRoute::SoftwareOnly;
	const bool softwareTakes = route == DecoderRoute::SoftwareOnly || route == DecoderRoute::Either;
	{
		const std::scoped_lock lock{ _mutex };
		if (arrival == Arrival::BackFromHardware)
		{
			++_waitingBundles;
			_forSoftware.push_front(std::move(bundle));
		}
		else
			(!softwareTakes ? _forHardware : !hardwareTakes ? _forSoftware : _either).push_back(std::move(bundle));
	}
	if (hardwareTakes)
		_hardwareWork.notify_one();
	if (softwareTakes)
		_softwareWork.notify_one();
}

void Dispatcher::complete()
{
	{
		const std::scoped_lock lock{ _mutex };
		if (++_completed < _requests.size())
			return;
	}
	_hardwareWork.notify_all();
	_softwareWork.notify_all();
}

} // namespace

std::vector<StagedResult> decodeStaged(std::span<const StagedRequest> requests, const StagedThreads& threads)
{
	assert_and_return_r(threads.io > 0 && threads.gpu > 0 && threads.cpu > 0 && threads.maxWaitingBundles > 0, std::vector<StagedResult>(requests.size()));
	return Dispatcher{ requests, threads }.run();
}

StagedResult decodeStagedSerially(const StagedRequest& request)
{
	StagedResult result;
	const Clock::time_point start = Clock::now();
	const std::optional<ReadBundle> read = readStage(request, result);
	if (!read)
		return result;

	DecoderKind kind = read->route == DecoderRoute::SoftwareOnly ? DecoderKind::Software : DecoderKind::Hardware;
	for (bool done = false; !done; kind = DecoderKind::Software)
	{
		const Clock::time_point decodeStart = Clock::now();
		done = takeDecoded(decodePackets(read->bundle, result.frames.size(), request.box, kind), kind, read->route, result);
		result.decodeMs += msBetween(decodeStart, Clock::now());
	}
	result.totalMs = msBetween(start, Clock::now());
	return result;
}
