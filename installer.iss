#define MyAppName "Darkroom"
#define MyAppExeName "Darkroom.exe"
#define QuickroomName "Quickroom"
#define QuickroomExeName "Quickroom.exe"
#define IconDir "filetypes"
#define VCRedistExeName "vc_redist.x64.exe"
; Version, publisher and copyright are read from the built exe: Darkroom.pro is their single source of truth
#define MyAppExePath AddBackslash(SourcePath) + "dist\" + MyAppExeName
#define MyAppVersion GetVersionNumbersString(MyAppExePath)

[Setup]
; Fixed install identity: must never change, or upgrades stop finding existing installs
AppId={{E39F5C26-279C-4902-A64A-7560BF1D159F}
AppName={#MyAppName}
AppPublisher={#GetFileCompany(MyAppExePath)}
AppVersion={#MyAppVersion}
AppCopyright={#GetFileCopyright(MyAppExePath)}
; Setup.exe's own file version, which does not default to AppVersion
VersionInfoVersion={#MyAppVersion}
SetupIconFile={#SourcePath}\Darkroom\res\darkroom.ico
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
OutputDir=.
OutputBaseFilename={#MyAppName}

ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
; Carries SetupIconFile's icon whichever apps are installed
UninstallDisplayIcon={uninstallexe}
; Makes Setup notify the shell of the [Registry] associations, so icons appear without a logoff
ChangesAssociations=yes

SolidCompression=true
LZMANumBlockThreads=4
Compression=lzma2/ultra64
LZMAUseSeparateProcess=yes
LZMABlockSize=8192

[Types]
; Only a custom type: the components page shows the checkboxes without a type list
Name: custom; Description: "Custom"; Flags: iscustom

[Components]
; NextButtonClick requires at least one selected.
Name: darkroom;  Description: "{#MyAppName} - organize, label and compare photos and videos"; Types: custom
Name: quickroom; Description: "{#QuickroomName} - fast image and video browser and viewer"; Types: custom

[InstallDelete]
; Removes the files of a component unticked on reinstall
Type: files; Name: "{app}\{#MyAppExeName}"; Components: not darkroom
Type: files; Name: "{autoprograms}\{#MyAppName}.lnk"; Components: not darkroom
Type: files; Name: "{autodesktop}\{#MyAppName}.lnk"; Components: not darkroom
Type: files; Name: "{app}\{#QuickroomExeName}"; Components: not quickroom
Type: files; Name: "{autoprograms}\{#QuickroomName}.lnk"; Components: not quickroom
Type: files; Name: "{autodesktop}\{#QuickroomName}.lnk"; Components: not quickroom
Type: filesandordirs; Name: "{app}\{#IconDir}"; Components: not quickroom

[Files]
; Each app exe has its own entry so ignoreversion forces overwrite on same-version rebuilds. Being non-wildcard
; Sources, they also make a missing exe (e.g. a failed build) a hard compile error instead of a silent broken installer.
Source: "{#SourcePath}\dist\{#MyAppExeName}";    DestDir: "{app}"; Flags: ignoreversion; Components: darkroom
Source: "{#SourcePath}\dist\{#QuickroomExeName}"; DestDir: "{app}"; Flags: ignoreversion; Components: quickroom
; The runtime both apps share
Source: "{#SourcePath}\dist\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs; Excludes: "{#VCRedistExeName},{#MyAppExeName},{#QuickroomExeName}"
Source: "{#SourcePath}\dist\{#VCRedistExeName}";  DestDir: "{tmp}"; Flags: deleteafterinstall
Source: "{#SourcePath}\LICENSE"; DestDir: "{app}"
Source: "{#SourcePath}\NOTICE";  DestDir: "{app}"
; Committed source assets, not build output, so they come from the repo rather than dist.
; ignoreversion: .ico files carry no version info, so an upgrade would otherwise compare timestamps.
Source: "{#SourcePath}\quickroom\res\filetypes\*.ico"; DestDir: "{app}\{#IconDir}"; Flags: ignoreversion; Components: quickroom

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Components: darkroom
Name: "{autoprograms}\{#QuickroomName}"; Filename: "{app}\{#QuickroomExeName}"; Components: quickroom
Name: "{autoprograms}\Uninstall {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon
Name: "{autodesktop}\{#QuickroomName}"; Filename: "{app}\{#QuickroomExeName}"; Tasks: quickroomdesktopicon

[Tasks]
; Literal descriptions, not {cm:CreateDesktopIcon}: that message takes no parameter, so two tasks using it read identically.
Name: desktopicon; Description: "Create a desktop icon for &{#MyAppName}"; GroupDescription: {cm:AdditionalIcons}; Components: darkroom
Name: quickroomdesktopicon; Description: "Create a desktop icon for &{#QuickroomName}"; GroupDescription: {cm:AdditionalIcons}; Components: quickroom

[Registry]
; A file's icon comes from whichever ProgID currently handles its extension, so a distinct icon per format
; requires a distinct ProgID per format. Windows 8+ forbids claiming the default handler programmatically:
; these entries only make Quickroom eligible, and the [Run] entry sends the user to Settings to choose.
; "not quickroom" entries remove the keys of a component unticked on reinstall.
#define ProgIdEntries(str ProgId, str TypeName, str IconStem) \
  'Root: HKA; Subkey: "Software\Classes\Quickroom.' + ProgId + '"; ValueType: string; ValueName: ""; ValueData: "' + TypeName + '"; Flags: uninsdeletekey; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\Quickroom.' + ProgId + '\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\' + IconDir + '\' + IconStem + '.ico"; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\Quickroom.' + ProgId + '\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\' + QuickroomExeName + '"" ""%1"""; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\Quickroom.' + ProgId + '"; Flags: deletekey; Components: not quickroom'

; uninsdeletevalue, not uninsdeletekey: the extension keys are shared with every other app that opens the
; type, and we own only our own value inside them.
; FileAssociations needs no deletion entry: deleting Software\Quickroom removes it.
#define SuffixEntries(str Suffix, str ProgId) \
  'Root: HKA; Subkey: "Software\Classes\.' + Suffix + '\OpenWithProgids"; ValueType: string; ValueName: "Quickroom.' + ProgId + '"; ValueData: ""; Flags: uninsdeletevalue; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\' + QuickroomName + '\Capabilities\FileAssociations"; ValueType: string; ValueName: ".' + Suffix + '"; ValueData: "Quickroom.' + ProgId + '"; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\.' + Suffix + '\OpenWithProgids"; ValueName: "Quickroom.' + ProgId + '"; Flags: deletevalue; Components: not quickroom'

; Capabilities plus RegisteredApplications are what list Quickroom in Settings > Default apps at all.
; Software\Quickroom is the installer's own: the app's settings live under its organization's key.
Root: HKA; Subkey: "Software\{#QuickroomName}"; Flags: uninsdeletekeyifempty; Components: quickroom
Root: HKA; Subkey: "Software\{#QuickroomName}\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "{#QuickroomName}"; Flags: uninsdeletekey; Components: quickroom
Root: HKA; Subkey: "Software\{#QuickroomName}\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Fast image and video browser and viewer"; Components: quickroom
Root: HKA; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "{#QuickroomName}"; ValueData: "Software\{#QuickroomName}\Capabilities"; Flags: uninsdeletevalue; Components: quickroom
Root: HKA; Subkey: "Software\{#QuickroomName}"; Flags: deletekey; Components: not quickroom
Root: HKA; Subkey: "Software\RegisteredApplications"; ValueName: "{#QuickroomName}"; Flags: deletevalue; Components: not quickroom

; One ProgID per icon, then every suffix that maps to it.
; No .ico suffix, deliberately: Explorer draws each .ico from its own contents, and a type icon would replace that.
#emit ProgIdEntries("jpeg", "JPEG Image", "jpg")
#emit SuffixEntries("jpg",  "jpeg")
#emit SuffixEntries("jpeg", "jpeg")
#emit SuffixEntries("jfif", "jpeg")
#emit ProgIdEntries("png", "PNG Image", "png")
#emit SuffixEntries("png", "png")
#emit ProgIdEntries("webp", "WebP Image", "webp")
#emit SuffixEntries("webp", "webp")
#emit ProgIdEntries("tiff", "TIFF Image", "tiff")
#emit SuffixEntries("tif",  "tiff")
#emit SuffixEntries("tiff", "tiff")
#emit ProgIdEntries("gif", "GIF Image", "gif")
#emit SuffixEntries("gif", "gif")
#emit ProgIdEntries("bmp", "Bitmap Image", "bmp")
#emit SuffixEntries("bmp", "bmp")
#emit ProgIdEntries("svg", "SVG Image", "svg")
#emit SuffixEntries("svg", "svg")
#emit ProgIdEntries("mp4", "MP4 Video", "mp4")
#emit SuffixEntries("mp4", "mp4")
#emit SuffixEntries("m4v", "mp4")
#emit ProgIdEntries("mov", "QuickTime Movie", "mov")
#emit SuffixEntries("mov", "mov")
#emit ProgIdEntries("avi", "AVI Video", "avi")
#emit SuffixEntries("avi", "avi")
#emit ProgIdEntries("mkv", "Matroska Video", "mkv")
#emit SuffixEntries("mkv", "mkv")
#emit ProgIdEntries("webm", "WebM Video", "webm")
#emit SuffixEntries("webm", "webm")
#emit ProgIdEntries("wmv", "Windows Media Video", "wmv")
#emit SuffixEntries("wmv", "wmv")
#emit ProgIdEntries("mpeg", "MPEG Video", "mpg")
#emit SuffixEntries("mpg",  "mpeg")
#emit SuffixEntries("mpeg", "mpeg")
#emit ProgIdEntries("vob", "DVD Video", "vob")
#emit SuffixEntries("vob", "vob")
#emit ProgIdEntries("mts", "MPEG Transport Stream", "mts")
#emit SuffixEntries("m2ts", "mts")
#emit SuffixEntries("mts",  "mts")
#emit SuffixEntries("ts",   "mts")
#emit ProgIdEntries("flv", "Flash Video", "flv")
#emit SuffixEntries("flv", "flv")

; Camera raws: every suffix is its own format, ProgID and icon.
#define RawEntries(str Suffix, str TypeName) \
  ProgIdEntries(Suffix, TypeName, Suffix) + NewLine + SuffixEntries(Suffix, Suffix)

#emit RawEntries("cr3",  "Canon CR3 Raw Image")
#emit RawEntries("cr2",  "Canon CR2 Raw Image")
#emit RawEntries("crw",  "Canon CRW Raw Image")
#emit RawEntries("nef",  "Nikon NEF Raw Image")
#emit RawEntries("nefx", "Nikon NEFX Raw Image")
#emit RawEntries("nrw",  "Nikon NRW Raw Image")
#emit RawEntries("arw",  "Sony ARW Raw Image")
#emit RawEntries("arq",  "Sony ARQ Raw Image")
#emit RawEntries("sr2",  "Sony SR2 Raw Image")
#emit RawEntries("srf",  "Sony SRF Raw Image")
#emit RawEntries("raf",  "Fujifilm RAF Raw Image")
#emit RawEntries("dng",  "DNG Raw Image")
#emit RawEntries("orf",  "Olympus ORF Raw Image")
#emit RawEntries("rw2",  "Panasonic RW2 Raw Image")
#emit RawEntries("raw",  "Panasonic Raw Image")
#emit RawEntries("rwl",  "Leica RWL Raw Image")
#emit RawEntries("pef",  "Pentax PEF Raw Image")
#emit RawEntries("3fr",  "Hasselblad 3FR Raw Image")
#emit RawEntries("fff",  "Hasselblad FFF Raw Image")
#emit RawEntries("iiq",  "Phase One IIQ Raw Image")
#emit RawEntries("ari",  "ARRIRAW Image")
#emit RawEntries("srw",  "Samsung SRW Raw Image")
#emit RawEntries("mrw",  "Minolta MRW Raw Image")
#emit RawEntries("mdc",  "Minolta MDC Raw Image")
#emit RawEntries("mos",  "Leaf MOS Raw Image")
#emit RawEntries("mef",  "Mamiya MEF Raw Image")
#emit RawEntries("dcr",  "Kodak DCR Raw Image")
#emit RawEntries("kdc",  "Kodak KDC Raw Image")
#emit RawEntries("k25",  "Kodak K25 Raw Image")
#emit RawEntries("erf",  "Epson ERF Raw Image")
#emit RawEntries("bay",  "Casio BAY Raw Image")

; "Browse with Quickroom" in the classic context menu; Windows 11 shows it under "Show more options".
#define BrowseVerbEntries(str ClassKey) \
  'Root: HKA; Subkey: "Software\Classes\' + ClassKey + '\shell\' + QuickroomName + '"; ValueType: string; ValueName: ""; ValueData: "Browse with ' + QuickroomName + '"; Flags: uninsdeletekey; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\' + ClassKey + '\shell\' + QuickroomName + '"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\' + QuickroomExeName + ',0"; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\' + ClassKey + '\shell\' + QuickroomName + '\command"; ValueType: string; ValueName: ""; ValueData: """{app}\' + QuickroomExeName + '"" ""%V"""; Components: quickroom' + NewLine + \
  'Root: HKA; Subkey: "Software\Classes\' + ClassKey + '\shell\' + QuickroomName + '"; Flags: deletekey; Components: not quickroom'

; Directory\Background: the empty space inside an open folder.
#emit BrowseVerbEntries("Directory")
#emit BrowseVerbEntries("Directory\Background")
#emit BrowseVerbEntries("Drive")

; Deliberately no Applications\Quickroom.exe entry, in either form:
;   registered - a second, identical-looking Quickroom appears in the Open With dialog. Choosing it sets
;     UserChoice to the application, and an application has one icon for every type it opens.
;   NoOpenWith - a type whose UserChoice already is the application loses its Change button in Properties and
;     its row in Settings. Windows sets that UserChoice once the exe is picked by browsing.
; Quickroom is listed through the OpenWithProgids values.
; deletekey: a past version wrote this key with NoOpenWith. HKLM, not HKA: the per-user key is Windows' own.
Root: HKLM; Subkey: "Software\Classes\Applications\{#QuickroomExeName}"; Flags: deletekey

[Run]
Filename: "{tmp}\{#VCRedistExeName}"; Parameters: "/install /quiet /norestart"; StatusMsg: Installing Microsoft C++ Runtime...; Flags: runhidden waituntilterminated skipifdoesntexist
Filename: "{app}\{#MyAppExeName}"; Description: {cm:LaunchProgram,{#MyAppName}}; Flags: nowait postinstall skipifsilent; Components: darkroom
Filename: "{app}\{#QuickroomExeName}"; Description: {cm:LaunchProgram,{#QuickroomName}}; Flags: nowait postinstall skipifsilent; Components: quickroom and not darkroom
; shellexec: ms-settings: is a URI, not an exe. runasoriginaluser: Setup is elevated and Settings will not
; launch under an elevated token. The registeredAppMachine query needs Windows 11 22H2; older builds ignore
; it and open the plain Default apps page.
Filename: "ms-settings:defaultapps?registeredAppMachine={#QuickroomName}"; Description: "Choose which file types &{#QuickroomName} opens"; Flags: shellexec nowait postinstall skipifsilent runasoriginaluser unchecked; Components: quickroom

[UninstallDelete]
Type: dirifempty; Name: "{app}\{#IconDir}"
Type: dirifempty; Name: "{app}"

[Code]
// Also runs on silent installs, which then exit when it returns False.
function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := (CurPageID <> wpSelectComponents) or WizardIsComponentSelected('darkroom') or WizardIsComponentSelected('quickroom');
  if not Result then
    SuppressibleMsgBox('Select at least one application to install.', mbError, MB_OK, IDOK);
end;

function Shell_GetCachedImageIndexW(IconPath: String; IconIndex: Integer; Flags: Cardinal): Integer;
  external 'Shell_GetCachedImageIndexW@shell32.dll stdcall';
procedure SHUpdateImageW(IconPath: String; IconIndex: Integer; Flags: Cardinal; ImageIndex: Integer);
  external 'SHUpdateImageW@shell32.dll stdcall';

// Makes the shell reload each .ico overwritten in place: it caches icons by path.
procedure CurStepChanged(CurStep: TSetupStep);
var
  Dir, IconPath: String;
  ImageIndex: Integer;
  Rec: TFindRec;
begin
  if CurStep <> ssPostInstall then
    exit;
  Dir := ExpandConstant('{app}\{#IconDir}\');
  if FindFirst(Dir + '*.ico', Rec) then
  try
    repeat
      IconPath := Dir + Rec.Name;
      ImageIndex := Shell_GetCachedImageIndexW(IconPath, 0, 0);
      if ImageIndex >= 0 then
        SHUpdateImageW(IconPath, 0, 0, ImageIndex);
    until not FindNext(Rec);
  finally
    FindClose(Rec);
  end;
end;