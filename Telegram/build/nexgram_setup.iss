; Установщик Nexgram (Inno Setup 6).
;
; Сборка:  ISCC.exe /DMyAppVersion=0.6.0 Telegram\build\nexgram_setup.iss
; Берёт готовую сборку из out\Release (Nexgram.exe, modules, nexgram_backend)
; и кладёт установщик туда же: out\Release\Nexgram-0.6.0-x64-setup.exe.
;
; Ставится в %APPDATA%\Nexgram без прав администратора. Рядом с exe сразу
; создаётся папка tdata — так Nexgram хранит данные у себя и не смешивается
; с установленным AyuGram (внутренние пути у них общие). При удалении
; данные (tdata) НЕ удаляются.

#ifndef MyAppVersion
  #define MyAppVersion "0.6.0"
#endif
#define MyAppName "Nexgram"
#define MyAppPublisher "Furigin"
#define MyAppURL "https://github.com/Furigin/Nexgram"
#define MyAppExeName "Nexgram.exe"
#define ReleasePath SourcePath + "..\..\out\Release"

[Setup]
AppId={{B0B14872-4F9F-448E-87C9-989EE4162C8E}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={userappdata}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
OutputDir={#ReleasePath}
OutputBaseFilename=Nexgram-{#MyAppVersion}-x64-setup
SetupIconFile={#SourcePath}..\Resources\art\icon256.ico
UninstallDisplayName={#MyAppName}
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2/ultra64
SolidCompression=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=force
WizardStyle=modern
VersionInfoVersion={#MyAppVersion}.0
LicenseFile={#SourcePath}..\..\LICENSE

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Dirs]
; Данные рядом с программой (см. комментарий в начале файла).
Name: "{app}\tdata"

[Files]
Source: "{#ReleasePath}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#ReleasePath}\modules\*"; DestDir: "{app}\modules"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#ReleasePath}\nexgram_backend\*"; DestDir: "{app}\nexgram_backend"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
; Без skipifsilent: после тихого обновления Nexgram запустится сам.
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#MyAppName}}"; Flags: nowait postinstall

[UninstallDelete]
; Только то, что программа создаёт сама рядом с собой (кроме tdata).
Type: files; Name: "{app}\log.txt"
