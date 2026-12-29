#include "VideoDecoding/DecodeDispatcher.h"
#include "Core/CpuThreadPool.h"
#include "Core/FileReads.h"
#include "Core/IoThreadPool.h"

#include "assert/advanced_assert.h"
#include "threading/call_and_wait.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <expected>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace VideoDecoding {

namespace {

using Clock = std::chrono::steady_clock;

double msBetween(Clock::time_point from, Clock::time_point to)
{
	return std::chrono::duration<double, std::milli>(to - from).count();
}

DecodedFrame cancelledFrame()
{
	return { .failure = DecodeFailure::Cancelled, .error = QStringLiteral("cancelled") };
}

// One request on its way through the stages.
// Completes exactly once: by complete(), else on destruction as Cancelled. Never destroyed or completed under the dispatcher's mutex: onDone may dispatch.
class Pending
{
public:
	Pending(FrameRequest request, std::function<void(RequestedFrames)> onDone) : request{ std::move(request) }, _onDone{ std::move(onDone) } {}
	Pending(const Pending&) = delete;
	Pending& operator=(const Pending&) = delete;

	~Pending()
	{
		if (!_onDone)
			return;
		result.frames.clear();
		result.failure = cancelledFrame();
		complete();
	}

	void complete()
	{
		if (readStart != Clock::time_point{})
			result.totalMs = msBetween(readStart, Clock::now());
		std::exchange(_onDone, nullptr)(std::move(result));
	}

	const FrameRequest request;
	RequestedFrames result;
	Clock::time_point readStart; // zero until the read starts
	Clock::time_point queued;    // when the bundle last entered a decode queue

private:
	std::function<void(RequestedFrames)> _onDone;
};

using PendingPtr = std::unique_ptr<Pending>;

// The non-empty parts: a kind with no decoder for the codec names none
QString joined(const QString& earlier, const QString& later, const QString& separator)
{
	return earlier.isEmpty() ? later : later.isEmpty() ? earlier : earlier + separator + later;
}

// What the file's header left out, from a decoded frame. The frame's transfer function replaces the header's, which can state an HLG video's SDR fallback.
void completeProperties(VideoProperties& properties, const DecodedFrame& frame)
{
	if (properties.bitDepth < 0)
		properties.bitDepth = frame.bitDepth;
	if (frame.transfer != TransferFunction::Unknown)
		properties.transfer = frame.transfer;
	if (properties.displaySize.isEmpty())
		properties.displaySize = frame.displaySize;
}

// decodePackets's frames and failure added to result's. False when the frames left are to decode in software: the hardware failed in its decoder,
// and the route allows software.
bool takeDecoded(DecodedPackets decoded, DecoderKind kind, DecoderRoute route, RequestedFrames& result)
{
	std::ranges::move(decoded.frames, std::back_inserter(result.frames));
	if (decoded.failure.error.isEmpty())
	{
		result.failure = {};
		if (!result.frames.empty())
			completeProperties(result.properties, result.frames.front());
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

// A read request's bundle on its way through the decode queues
struct QueuedBundle
{
	PendingPtr pending;
	PacketBundle bundle;
	DecoderRoute route = DecoderRoute::Either;
};

// The window: a place is taken when a request's read is started, and freed when a decoder takes its bundle, its read fails, or it turns out cancelled
// before its read.
// Each started read, and each queued bundle, frees its place in the end: the GPU threads wake for their queues, and a CPU task is enqueued for each
// bundle software may take, up to the cap; a task that ends enqueues the next while bundles wait.
class Dispatcher
{
public:
	static Dispatcher& instance()
	{
		static Dispatcher dispatcher;
		return dispatcher;
	}

	~Dispatcher() { finish(); }

	void setLimits(int gpuThreads, int cpuTasks)
	{
		const std::scoped_lock lock{ _mutex };
		assert_and_return_r(!_started && gpuThreads > 0 && cpuTasks > 0, );
		_gpuThreadCount = static_cast<size_t>(gpuThreads);
		_cpuTaskCap = static_cast<size_t>(cpuTasks);
	}

	void submit(PendingPtr pending);
	void finish();

private:
	// Read: its place was taken when its read started. BackFromHardware: it takes a place again, and waits ahead of the bundles not started.
	enum class Arrival { Read, BackFromHardware };

	void read(PendingPtr pending);
	void queue(QueuedBundle item, Arrival arrival);
	void decodeOnGpuThread();
	void runCpuTask();
	// decodePackets of kind, timed into the request's result. False when the frames left are to decode in software.
	bool decode(QueuedBundle& item, DecoderKind kind);
	// The request's cancellation, and the dispatcher's at shutdown
	[[nodiscard]] std::function<bool()> cancellation(const Pending& pending) const;

	// Under _mutex: the requests whose reads the window has room for, their places taken
	[[nodiscard]] std::vector<PendingPtr> takeAdmittedReads();
	// Under _mutex: the CPU tasks to enqueue for the bundles software may take, counted as queued
	[[nodiscard]] size_t takeCpuTasksNeeded();
	// Outside _mutex
	void startReads(std::vector<PendingPtr> reads);
	void startCpuTasks(size_t count);
	// Outside _mutex: frees the place of a request whose bundle will not reach a decode queue
	void freePlace();

	std::mutex _mutex; // guards the members below
	std::condition_variable _gpuWork;
	std::deque<PendingPtr> _unread;
	std::deque<QueuedBundle> _forHardware, _forSoftware, _either;
	size_t _placesTaken = 0; // requests being read, or bundles in a decode queue
	size_t _cpuTasksQueued = 0, _cpuTasksRunning = 0;
	size_t _gpuThreadCount = 2; // the count measured (docs/video-thumbnail-performance.md)
	size_t _cpuTaskCap = 0;     // 0 until the first dispatch: cpuThreadPool()'s worker count, unless set
	std::vector<std::thread> _gpuThreads;
	bool _started = false;
	std::atomic<bool> _stopping = false; // also read without _mutex: by cancellation()
};

void Dispatcher::submit(PendingPtr pending)
{
	std::vector<PendingPtr> reads;
	{
		const std::scoped_lock lock{ _mutex };
		if (_stopping)
			return; // pending completes as Cancelled once the lock is released
		if (!_started)
		{
			_started = true;
			if (_cpuTaskCap == 0)
				_cpuTaskCap = cpuThreadPool().maxWorkersCount();
			for (size_t i = 0; i < _gpuThreadCount; ++i)
				_gpuThreads.emplace_back([this] { decodeOnGpuThread(); });
		}
		if (pending->request.ahead)
			_unread.push_front(std::move(pending));
		else
			_unread.push_back(std::move(pending));
		reads = takeAdmittedReads();
	}
	startReads(std::move(reads));
}

void Dispatcher::finish()
{
	std::deque<PendingPtr> unread;
	std::deque<QueuedBundle> forHardware, forSoftware, either;
	std::vector<std::thread> gpuThreads;
	{
		const std::scoped_lock lock{ _mutex };
		_stopping = true;
		unread = std::move(_unread);
		forHardware = std::move(_forHardware);
		forSoftware = std::move(_forSoftware);
		either = std::move(_either);
		gpuThreads = std::move(_gpuThreads);
	}
	_gpuWork.notify_all();
	// A decode running sees the cancellation at its next packet
	for (std::thread& thread : gpuThreads)
		thread.join();
	// The requests taken above complete as Cancelled here, with the lock released
}

std::vector<PendingPtr> Dispatcher::takeAdmittedReads()
{
	std::vector<PendingPtr> reads;
	while (!_unread.empty() && _placesTaken < _gpuThreadCount + _cpuTaskCap)
	{
		reads.push_back(std::move(_unread.front()));
		_unread.pop_front();
		++_placesTaken;
	}
	return reads;
}

size_t Dispatcher::takeCpuTasksNeeded()
{
	// A queued task takes one bundle when it starts; it ends at once when a GPU thread took that bundle first
	const size_t waiting = _forSoftware.size() + _either.size();
	size_t tasks = 0;
	while (_cpuTasksQueued < waiting && _cpuTasksQueued + _cpuTasksRunning < _cpuTaskCap)
	{
		++_cpuTasksQueued;
		++tasks;
	}
	return tasks;
}

void Dispatcher::startReads(std::vector<PendingPtr> reads)
{
	// A request cancelled while it waited for a place completes as Cancelled here and gives its place to the next request.
	// A loop, not freePlace, which would recurse once per cancelled request: a scroll may cancel thousands of tiles.
	while (!reads.empty())
	{
		size_t cancelledCount = 0;
		for (PendingPtr& pending : reads)
		{
			if (cancellation(*pending)())
			{
				pending.reset();
				++cancelledCount;
				continue;
			}
			const QString path = pending->request.path;
			IoThreadPool::enqueue(path, [this, pending = std::move(pending)]() mutable { read(std::move(pending)); });
		}
		if (cancelledCount == 0)
			return;
		const std::scoped_lock lock{ _mutex };
		_placesTaken -= cancelledCount;
		reads = takeAdmittedReads();
	}
}

void Dispatcher::startCpuTasks(size_t count)
{
	for (size_t i = 0; i < count; ++i)
		cpuThreadPool().enqueue([this] { runCpuTask(); });
}

void Dispatcher::freePlace()
{
	std::vector<PendingPtr> reads;
	{
		const std::scoped_lock lock{ _mutex };
		--_placesTaken;
		reads = takeAdmittedReads();
	}
	startReads(std::move(reads));
}

std::function<bool()> Dispatcher::cancellation(const Pending& pending) const
{
	return [this, &isCancelled = pending.request.isCancelled] { return _stopping || (isCancelled && isCancelled()); };
}

void Dispatcher::read(PendingPtr pending)
{
	Pending& request = *pending;
	request.readStart = Clock::now();
	std::expected<PacketBundle, DecodedFrame> bundle = [&]() -> std::expected<PacketBundle, DecodedFrame> {
		const FrameRequest& wanted = request.request;
		if (!wanted.yieldsToOperations)
			return readPackets(wanted.path, wanted.position, wanted.times, cancellation(request));

		const std::optional<FileReads::Read> fileRead = FileReads::tryBegin(wanted.path);
		if (!fileRead)
			return std::unexpected{ cancelledFrame() };
		return readPackets(wanted.path, wanted.position, wanted.times,
			[&fileRead, isCancelled = cancellation(request)] { return isCancelled() || fileRead->shouldStop(); });
	}();
	if (!bundle)
	{
		request.result.readMs = msBetween(request.readStart, Clock::now());
		request.result.failure = std::move(bundle.error());
		freePlace();
		pending->complete();
		return;
	}
	request.result.properties = bundle->properties();
	const DecoderRoute route = decoderRoute(*bundle);
	request.result.route = route;
	request.queued = Clock::now();
	request.result.readMs = msBetween(request.readStart, request.queued);
	queue({ .pending = std::move(pending), .bundle{ std::move(*bundle) }, .route = route }, Arrival::Read);
}

void Dispatcher::queue(QueuedBundle item, Arrival arrival)
{
	const DecoderRoute route = arrival == Arrival::BackFromHardware ? DecoderRoute::SoftwareOnly : item.route;
	const bool hardwareTakes = route != DecoderRoute::SoftwareOnly;
	const bool softwareTakes = route == DecoderRoute::SoftwareOnly || route == DecoderRoute::Either;
	size_t cpuTasks = 0;
	{
		const std::scoped_lock lock{ _mutex };
		if (_stopping)
			return; // item completes as Cancelled once the lock is released
		if (arrival == Arrival::BackFromHardware)
		{
			++_placesTaken;
			_forSoftware.push_front(std::move(item));
		}
		else
			(!softwareTakes ? _forHardware : !hardwareTakes ? _forSoftware : _either).push_back(std::move(item));
		cpuTasks = takeCpuTasksNeeded();
	}
	if (hardwareTakes)
		_gpuWork.notify_one();
	startCpuTasks(cpuTasks);
}

bool Dispatcher::decode(QueuedBundle& item, DecoderKind kind)
{
	Pending& request = *item.pending;
	const Clock::time_point start = Clock::now();
	request.result.waitMs += msBetween(request.queued, start);
	const bool done = takeDecoded(decodePackets(item.bundle, request.result.frames.size(), request.request.box, kind, cancellation(request)), kind,
		item.route, request.result);
	request.queued = Clock::now();
	request.result.decodeMs += msBetween(start, request.queued);
	return done;
}

void Dispatcher::decodeOnGpuThread()
{
	for (;;)
	{
		std::optional<QueuedBundle> item;
		std::vector<PendingPtr> reads;
		{
			std::unique_lock lock{ _mutex };
			_gpuWork.wait(lock, [this] { return _stopping || !_forHardware.empty() || !_either.empty(); });
			if (_stopping)
				return;
			std::deque<QueuedBundle>& taken = !_forHardware.empty() ? _forHardware : _either;
			item.emplace(std::move(taken.front()));
			taken.pop_front();
			--_placesTaken;
			reads = takeAdmittedReads();
		}
		startReads(std::move(reads));

		if (decode(*item, DecoderKind::Hardware))
			item->pending->complete();
		else
			queue(std::move(*item), Arrival::BackFromHardware);
	}
}

void Dispatcher::runCpuTask()
{
	std::optional<QueuedBundle> item;
	std::vector<PendingPtr> reads;
	{
		const std::scoped_lock lock{ _mutex };
		--_cpuTasksQueued;
		if (_stopping)
			return;
		std::deque<QueuedBundle>& taken = !_forSoftware.empty() ? _forSoftware : _either;
		if (taken.empty())
			return;
		item.emplace(std::move(taken.front()));
		taken.pop_front();
		--_placesTaken;
		++_cpuTasksRunning;
		reads = takeAdmittedReads();
	}
	startReads(std::move(reads));

	// Software decodes every frame left, or fails for good
	decode(*item, DecoderKind::Software);
	size_t cpuTasks = 0;
	{
		const std::scoped_lock lock{ _mutex };
		--_cpuTasksRunning;
		cpuTasks = takeCpuTasksNeeded();
	}
	// Before onDone: the tasks are counted as queued, and a throw from onDone must not leave them unstarted
	startCpuTasks(cpuTasks);
	item->pending->complete();
}

} // namespace

void dispatchDecode(FrameRequest request, std::function<void(RequestedFrames)> onDone)
{
	Dispatcher::instance().submit(std::make_unique<Pending>(std::move(request), std::move(onDone)));
}

RequestedFrames dispatchDecodeAndWait(FrameRequest request)
{
	return callAndWait<RequestedFrames>([&request](auto onDone) { dispatchDecode(std::move(request), std::move(onDone)); });
}

void setDispatcherLimits(int gpuThreads, int cpuTasks)
{
	Dispatcher::instance().setLimits(gpuThreads, cpuTasks);
}

void finishDispatcher()
{
	Dispatcher::instance().finish();
}

} // namespace VideoDecoding
