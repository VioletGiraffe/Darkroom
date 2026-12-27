#include "Core/FileReads.h"
#include "PathComparison.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QHash>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <utility>
#include <vector>

namespace {

std::mutex mutex; // guards the variables below
std::condition_variable readEnded;
std::vector<QString> keysBeingRead;
QHash<QString, int> reservationCounts; // by key; no zero counts

// Requires the mutex.
bool isReserved(QString key)
{
	if (reservationCounts.empty())
		return false;

	// The path, then each folder above it
	for (qsizetype length = key.size(); length > 0; length = key.lastIndexOf('/'))
	{
		key.truncate(length);
		if (reservationCounts.contains(key))
			return true;
	}
	return false;
}

} // namespace

namespace FileReads {

Read::Read(QString key) noexcept
	: _key{ std::move(key) }
{
}

Read::Read(Read&& other) noexcept
	: _key{ std::exchange(other._key, {}) }
{
}

Read::~Read()
{
	if (_key.isEmpty())
		return;

	const std::scoped_lock lock{ mutex };
	const auto found = std::ranges::find(keysBeingRead, _key);
	assert_and_return_r(found != keysBeingRead.end(), );
	keysBeingRead.erase(found);
	readEnded.notify_all();
}

bool Read::shouldStop() const
{
	const std::scoped_lock lock{ mutex };
	return isReserved(_key);
}

std::optional<Read> tryBegin(const QString& path)
{
	QString key = pathComparisonKey(path);
	const std::scoped_lock lock{ mutex };
	if (isReserved(key))
		return std::nullopt;

	keysBeingRead.push_back(key);
	return Read{ std::move(key) };
}

Reservation::Reservation(const QStringList& paths)
{
	for (const QString& path : paths)
	{
		if (!path.isEmpty())
			_keys.push_back(pathComparisonKey(path));
	}

	std::unique_lock lock{ mutex };
	for (const QString& key : std::as_const(_keys))
		++reservationCounts[key];
	readEnded.wait(lock, [] { return std::ranges::none_of(keysBeingRead, &isReserved); });
}

Reservation::Reservation(Reservation&& other) noexcept
	: _keys{ std::exchange(other._keys, {}) }
{
}

Reservation::~Reservation()
{
	const std::scoped_lock lock{ mutex };
	for (const QString& key : std::as_const(_keys))
	{
		const auto count = reservationCounts.find(key);
		assert_and_return_r(count != reservationCounts.end(), );
		if (--count.value() == 0)
			reservationCounts.erase(count);
	}
}

} // namespace FileReads
