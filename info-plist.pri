# The macOS bundle's Info.plist, from the including project's res/Info.plist.
# Must be included after DESTDIR is set.

QMAKE_INFO_PLIST = res/Info.plist
# qmake's rule for the bundle's Info.plist lists no prerequisite: without this one, only a clean build picks up edits
infoPlistDependency.target = $$clean_path($${DESTDIR}/$${TARGET}.app/Contents/Info.plist)
infoPlistDependency.depends = $$QMAKE_INFO_PLIST
QMAKE_EXTRA_TARGETS += infoPlistDependency
