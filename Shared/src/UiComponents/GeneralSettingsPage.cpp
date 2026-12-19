#include "UiComponents/GeneralSettingsPage.h"
#include "Theme/Theme.h"
#include "UiComponents/SegmentedToggle.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QComboBox>
#include <QFormLayout>
#include <QVBoxLayout>
RESTORE_COMPILER_WARNINGS

namespace {

// The toggle's segments are System, Light, Dark - mapped explicitly, not by the enum's numbering.
int toggleIndex(Qt::ColorScheme scheme)
{
	switch (scheme)
	{
	case Qt::ColorScheme::Light: return 1;
	case Qt::ColorScheme::Dark: return 2;
	case Qt::ColorScheme::Unknown: break;
	}
	return 0;
}

Qt::ColorScheme schemeForToggleIndex(int index)
{
	switch (index)
	{
	case 1: return Qt::ColorScheme::Light;
	case 2: return Qt::ColorScheme::Dark;
	default: return Qt::ColorScheme::Unknown;
	}
}

} // namespace

GeneralSettingsPage::GeneralSettingsPage(QWidget* parent) : CSettingsPage(parent)
{
	setWindowTitle(tr("General"));

	auto* form = new QFormLayout;

	auto* schemeToggle = new SegmentedToggle({ tr("System"), tr("Light"), tr("Dark") }, this);
	schemeToggle->setCurrentIndex(toggleIndex(_initialThemeSelection.schemePreference));
	connect(schemeToggle, &SegmentedToggle::currentChanged, this, [](int index) {
		CThemeController::instance().setSchemePreference(schemeForToggleIndex(index));
	});
	form->addRow(tr("Color scheme:"), schemeToggle);

	// One selector per polarity; each shows only its themes and applies live, like the scheme toggle
	const auto addThemeSelector = [&](bool dark, const QString& label) {
		auto* combo = new QComboBox(this);
		for (const Theme::Theme& theme : Theme::allThemes())
		{
			if (theme.dark == dark)
				combo->addItem(theme.name);
		}
		// A stored name the combo does not hold leaves index 0 - the same first-of-polarity
		// fallback the theme resolution applies
		combo->setCurrentText(dark ? _initialThemeSelection.darkThemeName : _initialThemeSelection.lightThemeName);
		connect(combo, &QComboBox::currentTextChanged, this, [dark](const QString& name) {
			CThemeController::instance().setThemeName(dark, name);
		});
		form->addRow(label, combo);
	};
	addThemeSelector(false, tr("Light theme:"));
	addThemeSelector(true, tr("Dark theme:"));

	auto* layout = new QVBoxLayout(this);
	layout->addLayout(form);
	layout->addStretch();
}

void GeneralSettingsPage::rejectSettings()
{
	CThemeController::instance().setSelection(_initialThemeSelection);
}
