; The Windows installer for the friends beta, built in CI by Inno Setup 6 from the
; Windows x64 build (see .github/workflows/build.yml, windows-installer).
;
;   iscc /DAppVersion=0.1.0 /DBuild=<CI run number> /DSource=<folder of built plug-ins> /O<output folder> Keel.iss
;
; Build tells beta drops of one version apart (file name, Apps list, upgrade); without it
; the installer has the plain version.

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifdef Build
  #define FullVersion AppVersion + "." + Build
  #define FileVersion AppVersion + "-build-" + Build
  #define VerName AppVersion + " beta (build " + Build + ")"
#else
  #define FullVersion AppVersion
  #define FileVersion AppVersion
  #define VerName AppVersion + " beta"
#endif
#ifndef Source
  #define Source "dist"
#endif

[Setup]
AppId={{1B0FC791-C8C7-4EE3-97A3-7BD969CF67AE}
AppName=Keel
AppVersion={#FullVersion}
VersionInfoVersion={#FullVersion}
AppVerName=Keel {#VerName}
AppPublisher=Keel
DefaultDirName={autopf}\Keel
DefaultGroupName=Keel
DisableProgramGroupPage=yes
OutputBaseFilename=Keel-{#FileVersion}-Windows-Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
UninstallDisplayName=Keel {#VerName}
UninstallDisplayIcon={app}\Keel.exe
; Several components' licences ask for their notices in documentation shipped with the
; binaries; the licence page shows them all (tools/third_party_licences.py builds the file).
LicenseFile=..\third-party-licences.txt
MinVersion=10.0

[Types]
Name: "full"; Description: "Everything"
Name: "custom"; Description: "Choose"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 plug-in (Cubase, Studio One, Ableton Live, Reaper and most others)"; Types: full custom
Name: "clap"; Description: "CLAP plug-in (Bitwig, Reaper and others)"; Types: full custom
Name: "app"; Description: "Standalone app"; Types: full custom

; A reinstall starts from clean folders: files an earlier build had but this one doesn't
; would otherwise stay inside the bundle, and a format left unticked this time would keep
; its old copy, which hosts would go on loading.
[InstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\Keel.vst3"
Type: files; Name: "{commoncf64}\CLAP\Keel.clap"
Type: files; Name: "{app}\Keel.exe"

[Files]
Source: "{#Source}\Keel.vst3\*"; DestDir: "{commoncf64}\VST3\Keel.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Source}\Keel.clap"; DestDir: "{commoncf64}\CLAP"; Components: clap; Flags: ignoreversion
Source: "{#Source}\Keel.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "..\third-party-licences.txt"; DestDir: "{app}"; DestName: "Third-party licences.txt"; Flags: ignoreversion
Source: "..\user-guide.html"; DestDir: "{app}"; DestName: "User guide.html"; Flags: ignoreversion

[Icons]
Name: "{group}\Keel"; Filename: "{app}\Keel.exe"; Components: app
Name: "{group}\Keel user guide"; Filename: "{app}\User guide.html"
Name: "{group}\Third-party licences"; Filename: "{app}\Third-party licences.txt"
Name: "{group}\Uninstall Keel"; Filename: "{uninstallexe}"

[Run]
Filename: "{app}\Keel.exe"; Description: "Open Keel now"; Flags: nowait postinstall skipifsilent; Components: app
Filename: "{app}\User guide.html"; Description: "Read the user guide"; Flags: shellexec nowait postinstall skipifsilent unchecked
