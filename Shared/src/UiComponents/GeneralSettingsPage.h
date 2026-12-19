#pragma once

#include "appdialogs/csettingspage.h"
#include "theme/cthemecontroller.h"

// The theme choices, a page of both apps' settings dialogs. They apply as they change; rejecting the dialog restores the initial ones.
class GeneralSettingsPage final : public CSettingsPage
{
public:
	explicit GeneralSettingsPage(QWidget* parent = nullptr);
	void acceptSettings() override {}
	void rejectSettings() override;

private:
	const CThemeController::Selection _initialThemeSelection = CThemeController::instance().selection();
};
