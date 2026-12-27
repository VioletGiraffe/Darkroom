#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QHash>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <stddef.h>

#include <optional>
#include <vector>

// Lexical, case/separator-insensitive path key. Does not resolve symlinks or junctions.
[[nodiscard]] QString pathComparisonKey(const QString& path);

// Whether path is one of roots or lies under one, by pathComparisonKey. Empty paths and roots never match.
[[nodiscard]] bool isPathAtOrUnder(const QString& path, const QStringList& roots);

// path below root, '/'-separated and spelled as in path, by pathComparisonKey. Empty for root itself; nullopt when path is not at or under root.
[[nodiscard]] std::optional<QString> pathRelativeTo(const QString& path, const QString& root);

// A completed move of a file or folder.
struct PathMove
{
	QString from;
	QString to;
};
// Finds where paths went. A lookup takes the same time however many moves there are.
class PathMoveLookup
{
public:
	explicit PathMoveLookup(std::vector<PathMove> moves);

	// path rebased by the first move from it or from a folder above it; path itself when no move applies.
	[[nodiscard]] QString pathAfterMoves(const QString& path) const;

private:
	std::vector<PathMove> _moves;
	QHash<QString, size_t> _firstMoveByKey; // pathComparisonKey of a move's origin -> index in _moves
};
