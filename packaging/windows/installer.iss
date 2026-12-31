#ifndef MyAppVersion
  #define MyAppVersion "1.6.1"
#endif
#ifndef DistDir
  #define DistDir "..\..\dist\BatteryWidget"
#endif

[Setup]
AppId={{8E92D6F1-94B3-4F2B-A16D-6B9F3F40C911}
AppName=BatteryWidget
AppVersion={#MyAppVersion}
AppPublisher=kiseqwe
AppPublisherURL=https://github.com/kiseqwe/BatteryWidget
AppSupportURL=https://github.com/kiseqwe/BatteryWidget/issues
DefaultDirName={localappdata}\Programs\BatteryWidget
DefaultGroupName=BatteryWidget
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=BatteryWidget-Windows-x64-Setup
SetupIconFile=..\..\resources\icons\app\battery-widget.ico
UninstallDisplayIcon={app}\battery-widget.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "autostart"; Description: "Запускати BatteryWidget автоматично при вході у Windows"; GroupDescription: "Автозапуск:"; Flags: checkedonce

[Files]
Source: "{#DistDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\BatteryWidget"; Filename: "{app}\battery-widget.exe"
Name: "{autodesktop}\BatteryWidget"; Filename: "{app}\battery-widget.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "BatteryWidget"; ValueData: """{app}\battery-widget.exe"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\battery-widget.exe"; Description: "{cm:LaunchProgram,BatteryWidget}"; Flags: nowait postinstall skipifsilent
