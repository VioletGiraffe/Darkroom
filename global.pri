# Must be included before anything adds to QMAKE_CXXFLAGS_WARN_ON: the warning levels below replace qmake's defaults

CONFIG += c++2b strict_c++

# The Release and Debug scopes depend on this outside Windows
mac* | linux* | freebsd {
	CONFIG(release, debug|release):CONFIG *= Release optimize_full
	CONFIG(debug, debug|release):CONFIG *= Debug
}

win*{
	QMAKE_CXXFLAGS += /MP /FS /std:c++latest /permissive- /Zc:__cplusplus /wd4251
	QMAKE_CXXFLAGS_WARN_ON = /W4
	DEFINES += WIN32_LEAN_AND_MEAN NOMINMAX _SCL_SECURE_NO_WARNINGS

	# Beyond -Zi in release, this makes qmake emit /Fd into OBJECTS_DIR - otherwise cl drops vc140.pdb next to the .pro
	CONFIG += force_debug_info
	Debug:QMAKE_LFLAGS += /DEBUG:FASTLINK /INCREMENTAL
	Release:QMAKE_CXXFLAGS += /GL
	Release:QMAKE_LFLAGS += /OPT:REF /OPT:ICF /TIME /LTCG /INCREMENTAL:NO
}

linux*|mac*|freebsd {
	QMAKE_CXXFLAGS_WARN_ON = -Wall -Wextra -Wno-missing-field-initializers # omitted aggregate fields take their defaults by design
	Release:DEFINES += NDEBUG=1
	Debug:DEFINES += _DEBUG
}

mac*{
	QMAKE_MACOSX_DEPLOYMENT_TARGET = 15.0
	QMAKE_TARGET_BUNDLE_PREFIX = com.violetgiraffe

	# Qt frameworks as system headers: moc output includes them outside DISABLE_COMPILER_WARNINGS
	QMAKE_CXXFLAGS += -iframework $$[QT_INSTALL_LIBS]

	# Qt 6.10's qyieldcpu.h calls the ACLE intrinsic __yield() on Apple Silicon without including <arm_acle.h>,
	# so clang rejects it as an implicit declaration. Force-include the header so the intrinsic is declared.
	QMAKE_CXXFLAGS += -include arm_acle.h
}
