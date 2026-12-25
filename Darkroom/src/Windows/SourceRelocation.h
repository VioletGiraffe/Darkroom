#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <vector>

class QWidget;
class Library;

// Optional per-file import relocation with interactive, byte-aware destination-collision handling.
namespace SourceRelocation
{
	enum class Mode { LeaveInPlace, Copy, Move };

	enum class Outcome { Import, Skip, KeepStaged };

	struct Relocation
	{
		Outcome outcome = Outcome::Import;
		QString importPath; // Only for Import: the relocated file, or the original one when it was not relocated
	};

	// One per path, in order. LeaveInPlace is a no-op.
	// File-operation failures fall back to the original path rather than dropping it.
	[[nodiscard]] std::vector<Relocation> relocateIfNeeded(Library& library, QWidget* dialogParent, const QStringList& paths, Mode mode,
		const QString& destFolder);
}
