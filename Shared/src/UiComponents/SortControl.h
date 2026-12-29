#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QFlags>
#include <QPushButton>
#include <QString>
RESTORE_COMPILER_WARNINGS

// Persisted values also define the field-toggle segment order.
namespace SortBy { enum { Name, Date, Type }; }
// The date SortBy::Date compares. Persisted values also define the toggle segment order.
namespace DateKind {
enum {
	Created,  // earliestFileDate(), not the file system's creation time alone
	Modified, // the file system's modification time
	Added,    // when the item was added to the library. Last because not every host offers it: the toggle index is the value
};
}

struct SortOrder
{
	int  sortBy = SortBy::Name;
	int  dateKind = DateKind::Modified;
	bool descending = false;
	bool favoritesFirst = false;
};

// Persistent sort-field, date kind, direction, and optional favorites-first popover. The host performs sorting from order().
class SortControl final : public QPushButton
{
	Q_OBJECT
public:
	// What the popover offers. A field's bit is 1 << its SortBy value.
	enum Option {
		NameField       = 1 << SortBy::Name,
		DateField       = 1 << SortBy::Date,
		TypeField       = 1 << SortBy::Type,
		FavoritesOption = 1 << 8,
		DateAddedOption = 1 << 9, // DateKind::Added; the other date kinds are always offered
	};
	Q_DECLARE_FLAGS(Options, Option)

	// The order persists under settingsGroup; defaultOrder applies until it does, and options must offer its field and date kind.
	// Without FavoritesOption, favoritesFirst stays false.
	SortControl(const QString& settingsGroup, const SortOrder& defaultOrder, Options options, QWidget* parent = nullptr);

	// The order a SortControl constructed with these arguments starts with.
	[[nodiscard]] static SortOrder savedOrder(const QString& settingsGroup, const SortOrder& defaultOrder, Options options);

	// Keeps its address for the control's lifetime.
	[[nodiscard]] const SortOrder& order() const { return _order; }

signals:
	void changed();

private:
	void openPopover();
	void updateFace();

	const QString _settingsGroup;
	const Options _options;
	SortOrder _order;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(SortControl::Options)
