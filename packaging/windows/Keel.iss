; The Windows installer for the friends beta, built in CI by Inno Setup 6 from the
; merged Windows download (see .github/workflows/build.yml, windows-installer).
;
;   iscc /DAppVersion=0.1.0 /DBuild=<CI run number> /DSource=<folder of the merged download> /O<output folder> Keel.iss
;
; Build tells beta drops of one version apart (file name, Apps list, upgrade); without it
; the installer has the plain version.
;
; The source folder holds the merged VST3 bundle (32 and 64-bit inside), CLAP\64-bit and
; CLAP\32-bit, Keel.exe and "Keel (32-bit).exe". On 64-bit Windows both sets go in,
; so 64-bit hosts and 32-bit hosts (or a bridge) each find a plug-in; on 32-bit Windows only
; the 32-bit set does.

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
ArchitecturesAllowed=x86compatible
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
Type: filesandordirs; Name: "{commoncf64}\VST3\Keel.vst3"; Check: Is64BitInstallMode
Type: filesandordirs; Name: "{commoncf32}\VST3\Keel.vst3"
Type: files; Name: "{commoncf64}\CLAP\Keel.clap"; Check: Is64BitInstallMode
Type: files; Name: "{commoncf32}\CLAP\Keel.clap"
Type: files; Name: "{app}\Keel.exe"

[Files]
; VST3: the 64-bit folder gets the bundle with both builds (a 64-bit host picks its own);
; the 32-bit folder, which 64-bit hosts may scan too, gets only the 32-bit build, so no
; host lists Keel twice. On 32-bit Windows only the 32-bit folder exists.
Source: "{#Source}\Keel.vst3\*"; DestDir: "{commoncf64}\VST3\Keel.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs; Check: Is64BitInstallMode
Source: "{#Source}\Keel.vst3\*"; Excludes: "\Contents\x86_64-win"; DestDir: "{commoncf32}\VST3\Keel.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs

; CLAP: each folder gets the build its hosts can load.
Source: "{#Source}\CLAP\64-bit\Keel.clap"; DestDir: "{commoncf64}\CLAP"; Components: clap; Flags: ignoreversion; Check: Is64BitInstallMode
Source: "{#Source}\CLAP\32-bit\Keel.clap"; DestDir: "{commoncf32}\CLAP"; Components: clap; Flags: ignoreversion

; The standalone app: 64-bit where Windows is, otherwise 32-bit.
Source: "{#Source}\Keel.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion; Check: Is64BitInstallMode
Source: "{#Source}\Keel (32-bit).exe"; DestDir: "{app}"; DestName: "Keel.exe"; Components: app; Flags: ignoreversion; Check: not Is64BitInstallMode

Source: "..\third-party-licences.txt"; DestDir: "{app}"; DestName: "Third-party licences.txt"; Flags: ignoreversion
Source: "..\user-guide.html"; DestDir: "{app}"; DestName: "User guide.html"; Flags: ignoreversion

[Icons]
Name: "{group}\Keel"; Filename: "{app}\Keel.exe"; Components: app
Name: "{group}\Keel user guide"; Filename: "{app}\User guide.html"
Name: "{group}\Third-party licences"; Filename: "{app}\Third-party licences.txt"
Name: "{group}\Uninstall Keel"; Filename: "{uninstallexe}"

[Run]
Filename: "{app}\Keel.exe"; Description: "Open Keel now"; Flags: nowait postinstall skipifsilent runasoriginaluser; Components: app
Filename: "{app}\User guide.html"; Description: "Read the user guide"; Flags: shellexec nowait postinstall skipifsilent unchecked runasoriginaluser
