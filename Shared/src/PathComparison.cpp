#include "PathComparison.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <utility>

QString pathComparisonKey(const QString& path)
{
	// Callers that must see through aliases canonicalize their shared root before using this lexical key.
	return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

bool isPathAtOrUnder(const QString& path, const QStringList& roots)
{
	if (path.isEmpty())
		return false;

	const QString key = pathComparisonKey(path);
	return std::any_of(roots.cbegin(), roots.cend(), [&key](const QString& root) {
		if (root.isEmpty())
			return false;
		const QString rootKey = pathComparisonKey(root);
		return key == rootKey || key.startsWith(rootKey + '/');
	});
}

std::optional<QString> pathRelativeTo(const QString& path, const QString& root)
{
	if (!isPathAtOrUnder(path, { root }))
		return std::nullopt;

	// By segment count: lowercasing can change a key's length.
	const QStringList segments = QDir::cleanPath(QDir::fromNativeSeparators(path)).split('/');
	const qsizetype rootDepth = pathComparisonKey(root).count('/') + 1;
	return segments.mid(rootDepth).join('/');
}

PathMoveLookup::PathMoveLookup(std::vector<PathMove> moves) : _moves(std::move(moves))
{
	for (size_t i = 0; i < _moves.size(); ++i)
		if (const QString key = pathComparisonKey(_moves[i].from); !key.isEmpty() && !_firstMoveByKey.contains(key))
			_firstMoveByKey.insert(key, i);
}

QString PathMoveLookup::pathAfterMoves(const QString& path) const
{
	if (_moves.empty() || path.isEmpty())
		return path;

	// The path, then each folder above it
	std::optional<size_t> firstMove;
	QString key = pathComparisonKey(path);
	for (qsizetype length = key.size(); length > 0; length = key.lastIndexOf('/'))
	{
		key.truncate(length);
		if (const auto found = _firstMoveByKey.constFind(key); found != _firstMoveByKey.cend())
			firstMove = std::min(*found, firstMove.value_or(*found));
	}
	if (!firstMove)
		return path;

	const PathMove& move = _moves[*firstMove];
	const std::optional<QString> relative = pathRelativeTo(path, move.from);
	assert_and_return_r(relative.has_value(), path);
	return relative->isEmpty() ? move.to : move.to + '/' + *relative;
}
