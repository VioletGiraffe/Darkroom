#include "App/AboutDialog.h"
#include "appdialogs/caboutdialog.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QApplication>
#include <QObject>
RESTORE_COMPILER_WARNINGS

void showAboutDialog(QWidget* parent)
{
	// Qt is not listed: CAboutDialog's version line shows it.
	const CAboutDialog::Acknowledgement acknowledgements[] = {
		{ QObject::tr("Raw decoding"),                 "LibRaw",                      "https://www.libraw.org",                       "LGPL 2.1 / CDDL 1.0" },
		{ QObject::tr("Video decoding"),               "FFmpeg",                      "https://ffmpeg.org",                           "LGPL 2.1+" },
		{ QObject::tr("JPEG codec"),                   "libjpeg-turbo",               "https://libjpeg-turbo.org",                    "IJG / BSD-3-Clause" },
		{ QObject::tr("Color management"),             "Little CMS",                  "https://www.littlecms.com",                    "MIT" },
		{ QObject::tr("Hash map"),                     "unordered_dense by martinus", "https://github.com/martinus/unordered_dense",  "MIT" },
		{ QObject::tr("Move-only function wrapper"),   "function2 by Naios",          "https://github.com/Naios/function2",           "BSL 1.0" },
		{ QObject::tr("Unit testing framework"),       "Catch2 v2 by catchorg",       "https://github.com/catchorg/Catch2/tree/v2.x", "BSL 1.0" },
		{ QObject::tr("Compile-time enum reflection"), "magic_enum by Neargye",       "https://github.com/Neargye/magic_enum",        "MIT" },
	};

	CAboutDialog dialog(QApplication::applicationVersion(), parent);
	dialog.addAcknowledgements(acknowledgements);
	dialog.exec();
}
