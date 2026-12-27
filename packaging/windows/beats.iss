; Inno Setup script of the SampleCloud Beats installer for Windows x64.
;
;   iscc /DAppVersion=0.2.0 /DStageDir=<folder> /DOutputDir=<folder> packaging\windows\beats.iss
;
; StageDir holds what packaging/windows/stage.ps1 copies there:
;   SampleCloud Beats.clap, SampleCloud Beats.vst3\ (bundle folder), SampleCloud Beats.exe (the
;   standalone app), LICENSE, THIRD_PARTY_NOTICES.md, TRADEMARKS.md, licenses\

#ifndef AppVersion
  #error Pass /DAppVersion=<version>
#endif
#ifndef StageDir
  #error Pass /DStageDir=<folder with the built files>
#endif
#ifndef OutputDir
  #define OutputDir "."
#endif

#define AppName "SampleCloud Beats"
#define AppPublisher "sample.cloud"
#define AppUrl "https://sample.cloud/beats"

[Setup]
; Never change the AppId: upgrades and the uninstaller find the installation by it.
AppId={{360D0EC9-212F-45A0-A3E8-B8D9A9176ED5}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppUrl}
AppSupportURL=https://github.com/agorka2000-droid/samplecloud-beats/issues
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
LicenseFile={#StageDir}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=SampleCloud-Beats-{#AppVersion}-windows-x64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile={#SourcePath}..\..\resources\icon\beats.ico
; For everyone (C:\Program Files\Common Files, needs admin rights), or for the current user only
; (%LOCALAPPDATA%\Programs\Common\CLAP and VST3, which hosts also scan): {autocf64} follows the choice.
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64
ArchitecturesInstallIn64BitMode=x64
MinVersion=10.0
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\SampleCloud Beats.exe
; A DAW that has the plugin loaded keeps the files open: offer to close it.
CloseApplications=yes

[Types]
Name: "full"; Description: "Plugins and the standalone app"
Name: "custom"; Description: "Choose what to install"; Flags: iscustom

[Components]
Name: "clap"; Description: "CLAP plugin (Common Files\CLAP)"; Types: full custom
Name: "vst3"; Description: "VST3 plugin (Common Files\VST3)"; Types: full custom
Name: "app"; Description: "Standalone app (runs without a DAW)"; Types: full custom

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut for the standalone app"; Components: app; Flags: unchecked

[Files]
Source: "{#StageDir}\SampleCloud Beats.clap"; DestDir: "{autocf64}\CLAP"; Components: clap; Flags: ignoreversion
Source: "{#StageDir}\SampleCloud Beats.vst3\*"; DestDir: "{autocf64}\VST3\SampleCloud Beats.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#StageDir}\SampleCloud Beats.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion
#if FileExists(StageDir + "\Orangator\orangator.dll")
Source: "{#StageDir}\Orangator\*"; DestDir: "{autocf64}\CLAP\Orangator"; Components: clap; Flags: ignoreversion recursesubdirs
Source: "{#StageDir}\Orangator\*"; DestDir: "{app}\Orangator"; Components: app; Flags: ignoreversion recursesubdirs
#endif
Source: "{#StageDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\TRADEMARKS.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\SampleCloud Beats.exe"; Components: app
Name: "{group}\Uninstall {#AppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\SampleCloud Beats.exe"; Components: app; Tasks: desktopicon

[Run]
Filename: "{app}\SampleCloud Beats.exe"; Description: "Start {#AppName}"; Components: app; Flags: nowait postinstall skipifsilent unchecked runasoriginaluser
