#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <optional>

// Keeps this process's thumbnail reads out of the way of operations that rename, move, delete or write files.
// Windows refuses to rename, move or delete a folder with an open file in it, and a file opened without delete sharing.
// A file still being written would be read incomplete.
// Usable from any thread. Paths compare by pathComparisonKey: links are not resolved.
namespace FileReads {

// Held while a file or a folder listing is open.
class Read final {
public:
	Read(Read&& other) noexcept;
	Read& operator=(Read&&) = delete;
	~Read();

	// An operation is waiting for this read to end.
	[[nodiscard]] bool shouldStop() const;

private:
	friend std::optional<Read> tryBegin(const QString& path);
	explicit Read(QString key) noexcept;

	QString _key; // empty once moved from
};

// nullopt while the path or a folder above it is reserved: do not open it.
[[nodiscard]] std::optional<Read> tryBegin(const QString& path);

// Held for the length of an operation on paths. The constructor waits for the reads in progress at and under them.
// The constructing thread must hold no Read: the wait covers every reserved path, another operation's too, so it could wait for that Read forever.
class Reservation final {
public:
	explicit Reservation(const QStringList& paths);
	Reservation(Reservation&& other) noexcept;
	Reservation& operator=(Reservation&&) = delete;
	~Reservation();

private:
	QStringList _keys; // empty once moved from
};

} // namespace FileReads
