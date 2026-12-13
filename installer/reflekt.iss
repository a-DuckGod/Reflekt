; Reflekt installer (Inno Setup 6).
;   scripts\build-installer.ps1 builds it from build\stage (scripts\stage-release.ps1).
;
; Layout:
;   {app}\bin\            reflekt_core.dll, private FFmpeg (bin\ffmpeg), Studio, Transcode, Qt runtime
;   {app}\library\        built-in scenes (offered to each user's store once)
;   {app}\plugin\         Reflekt.prm (master copy)
;   <MediaCore>\Reflekt\  Reflekt.prm, for every host folder picked on the "Adobe hosts" page
; User data (%LOCALAPPDATA%\Reflekt: scenes, logs) is never touched, also not on uninstall.
;
; Silent update (used by Reflekt's updater):
;   setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS [/RESTARTAPP=studio|transcode]
; keeps the previous components and host folders.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef Stage
  #define Stage "..\build\stage"
#endif
#ifndef OutDir
  #define OutDir "..\build\installer"
#endif
#define AppName "Reflekt"

[Setup]
AppId={{6A3C2F71-9B0E-4C8D-A5E2-1F4B7D90C3E8}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Reflekt
AppComments=FFmpeg-based exporter for Adobe Premiere Pro and Media Encoder, with Reflekt Studio and Reflekt Transcode
DefaultDirName={autopf}\Reflekt
DisableDirPage=auto
DefaultGroupName=Reflekt
DisableProgramGroupPage=yes
#ifdef UiPreview
; Test build only (ISCC /DUiPreview): runs unelevated so a script can walk and capture the
; wizard pages. Never published; it would fail to install into Program Files.
PrivilegesRequired=lowest
#else
PrivilegesRequired=admin
#endif
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
OutputDir={#OutDir}
OutputBaseFilename=Reflekt-{#AppVersion}-setup
Compression=lzma2/max
SolidCompression=yes
; the 32-bit compiler runs out of memory without a separate compressor process
LZMAUseSeparateProcess=yes
WizardStyle=modern
LicenseFile={#Stage}\licenses\Reflekt-GPL-3.0.txt
SetupIconFile=..\studio\assets\reflekt.ico
UninstallDisplayIcon={app}\bin\ReflektStudio.exe
UninstallDisplayName={#AppName} {#AppVersion}
CloseApplications=yes
CloseApplicationsFilter=*.exe,*.dll,*.prm
RestartApplications=no
SetupLogging=yes
; The optional "Send to" shortcut is per-user on purpose: it goes to the user who ran setup.
UsedUserAreasWarning=no
VersionInfoVersion={#AppVersion}
#ifdef SignTool
; Authenticode signing of setup.exe and its uninstaller: scripts\build-installer.ps1 -SignCommand
; passes /DSignTool=reflekt and the command as /Sreflekt=... (see docs\release-on-github.md).
SignTool={#SignTool}
SignedUninstaller=yes
#endif
UsePreviousAppDir=yes
UsePreviousSetupType=yes
UsePreviousTasks=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "tr"; MessagesFile: "compiler:Languages\Turkish.isl"

[Types]
Name: "full"; Description: "{cm:TypeFull}"
Name: "custom"; Description: "{cm:TypeCustom}"; Flags: iscustom

[Components]
Name: "core"; Description: "{cm:CompCore}"; Types: full custom; Flags: fixed
Name: "premiere"; Description: "{cm:CompPremiere}"; Types: full
Name: "studio"; Description: "{cm:CompStudio}"; Types: full
Name: "transcode"; Description: "{cm:CompTranscode}"; Types: full
Name: "ffmpeg"; Description: "{cm:CompFFmpeg}"; Types: full

[Tasks]
Name: "startmenu"; Description: "{cm:TaskStartMenu}"; Components: studio transcode
Name: "sendto"; Description: "{cm:TaskSendTo}"; Components: transcode; Flags: unchecked

[Files]
; core + CLI
Source: "{#Stage}\bin\reflekt_core.dll"; DestDir: "{app}\bin"; Components: core; Flags: ignoreversion
Source: "{#Stage}\bin\reflekt-cli.exe"; DestDir: "{app}\bin"; Components: core; Flags: ignoreversion
Source: "{#Stage}\bin\reflekt-encoder.exe"; DestDir: "{app}\bin"; Components: core; Flags: ignoreversion
Source: "{#Stage}\library\*.json"; DestDir: "{app}\library"; Components: core; Flags: ignoreversion
Source: "{#Stage}\licenses\*"; DestDir: "{app}\licenses"; Components: core; Flags: ignoreversion
; FFmpeg (GPL build, private DLL names)
Source: "{#Stage}\bin\ffmpeg\*.dll"; DestDir: "{app}\bin\ffmpeg"; Components: ffmpeg; Flags: ignoreversion
; exporter (copied to the chosen MediaCore folders after install, see [Code])
Source: "{#Stage}\plugin\Reflekt.prm"; DestDir: "{app}\plugin"; Components: premiere; Flags: ignoreversion
; apps + Qt runtime (shared by Studio and Transcode)
Source: "{#Stage}\bin\ReflektStudio.exe"; DestDir: "{app}\bin"; Components: studio; Flags: ignoreversion
Source: "{#Stage}\bin\ReflektTranscode.exe"; DestDir: "{app}\bin"; Components: transcode; Flags: ignoreversion
Source: "{#Stage}\bin\Qt6*.dll"; DestDir: "{app}\bin"; Components: studio transcode; Flags: ignoreversion
Source: "{#Stage}\bin\dx*.dll"; DestDir: "{app}\bin"; Components: studio transcode; Flags: ignoreversion
Source: "{#Stage}\bin\qml\*"; DestDir: "{app}\bin\qml"; Components: studio transcode; Flags: ignoreversion recursesubdirs
Source: "{#Stage}\bin\platforms\*"; DestDir: "{app}\bin\platforms"; Components: studio transcode; Flags: ignoreversion recursesubdirs
Source: "{#Stage}\bin\imageformats\*"; DestDir: "{app}\bin\imageformats"; Components: studio transcode; Flags: ignoreversion recursesubdirs

[InstallDelete]
; files of an earlier version that this one no longer ships
Type: filesandordirs; Name: "{app}\bin\qml"
Type: filesandordirs; Name: "{app}\bin\ffmpeg"

[Icons]
Name: "{autoprograms}\Reflekt Studio"; Filename: "{app}\bin\ReflektStudio.exe"; Components: studio; Tasks: startmenu
Name: "{autoprograms}\Reflekt Transcode"; Filename: "{app}\bin\ReflektTranscode.exe"; Components: transcode; Tasks: startmenu
Name: "{usersendto}\Reflekt Transcode"; Filename: "{app}\bin\ReflektTranscode.exe"; Components: transcode; Tasks: sendto

[Run]
Filename: "{app}\bin\ReflektStudio.exe"; Description: "{cm:RunStudio}"; Components: studio; Flags: nowait postinstall skipifsilent unchecked
Filename: "{app}\bin\ReflektStudio.exe"; Components: studio; Flags: nowait runasoriginaluser; Check: RestartApp('studio')
Filename: "{app}\bin\ReflektTranscode.exe"; Components: transcode; Flags: nowait runasoriginaluser; Check: RestartApp('transcode')

[UninstallDelete]
Type: files; Name: "{app}\plugin-targets.txt"

[CustomMessages]
en.TypeFull=Everything
en.TypeCustom=Choose components
en.CompCore=Reflekt core (required)
en.CompPremiere=Exporter for Premiere Pro and Media Encoder
en.CompStudio=Reflekt Studio (scene editor)
en.CompTranscode=Reflekt Transcode (batch and watch folders)
en.CompFFmpeg=FFmpeg 8.1, GPL build (needed unless you point Reflekt at your own copy)
en.TaskStartMenu=Start menu shortcuts
en.TaskSendTo=Add Reflekt Transcode to Explorer's "Send to" menu
en.RunStudio=Open Reflekt Studio
en.HostsTitle=Adobe hosts
en.HostsSub=Choose where to install the exporter.
en.HostsInfo=Premiere Pro, Media Encoder and other Adobe video apps load exporters from a shared MediaCore plug-ins folder. Pick the folders to install into:
en.HostsCustom=Another MediaCore folder:
en.HostsNone=No Adobe video application was found. You can still install into a folder of your choice, or skip the exporter.
en.HostsFound=found
en.HostsMissing=not found
en.HostsUsedBy=· used by %1
en.HostsPickOne=Choose at least one folder for the exporter, or go back and untick the exporter component.
en.HostsBadCustom=The custom folder doesn't exist and its parent folder doesn't either:%n%1
en.AdobeRunning=Please close Adobe Premiere Pro and Adobe Media Encoder: they keep the exporter file in use.%n%nClick Retry when they are closed.
tr.TypeFull=Tümü
tr.TypeCustom=Bileşenleri seç
tr.CompCore=Reflekt çekirdeği (gerekli)
tr.CompPremiere=Premiere Pro ve Media Encoder için dışa aktarıcı
tr.CompStudio=Reflekt Studio (sahne düzenleyici)
tr.CompTranscode=Reflekt Transcode (toplu iş ve izlenen klasörler)
tr.CompFFmpeg=FFmpeg 8.1, GPL derlemesi (kendi kopyanızı göstermiyorsanız gerekli)
tr.TaskStartMenu=Başlat menüsü kısayolları
tr.TaskSendTo=Reflekt Transcode'u Gezgin'in "Gönder" menüsüne ekle
tr.RunStudio=Reflekt Studio'yu aç
tr.HostsTitle=Adobe uygulamaları
tr.HostsSub=Dışa aktarıcının kurulacağı yeri seçin.
tr.HostsInfo=Premiere Pro, Media Encoder ve diğer Adobe video uygulamaları dışa aktarıcıları ortak bir MediaCore eklenti klasöründen yükler. Kurulacak klasörleri seçin:
tr.HostsCustom=Başka bir MediaCore klasörü:
tr.HostsNone=Adobe video uygulaması bulunamadı. Yine de seçtiğiniz bir klasöre kurabilir ya da dışa aktarıcıyı atlayabilirsiniz.
tr.HostsFound=bulundu
tr.HostsMissing=bulunamadı
tr.HostsUsedBy=· kullanan: %1
tr.HostsPickOne=Dışa aktarıcı için en az bir klasör seçin ya da geri dönüp dışa aktarıcı bileşeninin işaretini kaldırın.
tr.HostsBadCustom=Özel klasör de üst klasörü de yok:%n%1
tr.AdobeRunning=Lütfen Adobe Premiere Pro ve Adobe Media Encoder'ı kapatın: dışa aktarıcı dosyasını kullanıyorlar.%n%nKapattığınızda Yeniden dene'ye tıklayın.

[Code]
const
  MaxHosts = 8;
var
  HostsPage: TWizardPage;
  HostChecks: array of TNewCheckBox;
  HostPaths: array of String;
  HostApps: array of String;   { which apps load from each folder }
  CustomCheck: TNewCheckBox;
  CustomEdit: TNewEdit;
  CustomBrowse: TNewButton;
  PrevTargets: String;

{ ---------- helpers ---------- }
function RestartApp(App: String): Boolean;
begin
  Result := CompareText(ExpandConstant('{param:RESTARTAPP|}'), App) = 0;
end;

function AdobeRunning(): Boolean;
var
  Code: Integer;
begin
  { tasklist + find: 0 when one of the processes is running }
  Exec(ExpandConstant('{cmd}'), '/C tasklist /NH /FI "IMAGENAME eq Adobe Premiere Pro.exe" | find /I "Premiere" >nul || tasklist /NH /FI "IMAGENAME eq Adobe Media Encoder.exe" | find /I "Encoder" >nul || tasklist /NH /FI "IMAGENAME eq PProHeadless.exe" | find /I "PProHeadless" >nul',
       '', SW_HIDE, ewWaitUntilTerminated, Code);
  Result := Code = 0;
end;

{ Adds a MediaCore folder (once) and the app that loads from it. }
procedure AddHost(const Path, App: String);
var
  I: Integer;
  P: String;
begin
  P := RemoveBackslashUnlessRoot(Path);
  if P = '' then Exit;
  for I := 0 to GetArrayLength(HostPaths) - 1 do
    if CompareText(HostPaths[I], P) = 0 then
    begin
      if (App <> '') and (Pos(App, HostApps[I]) = 0) then
        if HostApps[I] = '' then HostApps[I] := App else HostApps[I] := HostApps[I] + ', ' + App;
      Exit;
    end;
  if GetArrayLength(HostPaths) >= MaxHosts then Exit;
  SetArrayLength(HostPaths, GetArrayLength(HostPaths) + 1);
  SetArrayLength(HostApps, GetArrayLength(HostPaths));
  HostPaths[GetArrayLength(HostPaths) - 1] := P;
  HostApps[GetArrayLength(HostPaths) - 1] := App;
end;

{ Every installed Premiere Pro version (release and Beta) from the registry. A version key may
  carry its own CommonPluginInstallPath; otherwise CurrentVersion says where MediaCore is. }
procedure DetectPremiere(const Product: String);
var
  Keys: TArrayOfString;
  I: Integer;
  Base, V, Fallback: String;
begin
  Base := 'SOFTWARE\Adobe\' + Product;
  Fallback := '';
  if not RegQueryStringValue(HKLM64, Base + '\CurrentVersion', 'CommonPluginInstallPath', Fallback) then
    RegQueryStringValue(HKLM64, Base + '\CurrentVersion', 'Plug-InsDir', Fallback);
  if RegGetSubkeyNames(HKLM64, Base, Keys) then
    for I := 0 to GetArrayLength(Keys) - 1 do
      if CompareText(Keys[I], 'CurrentVersion') <> 0 then
      begin
        if not RegQueryStringValue(HKLM64, Base + '\' + Keys[I], 'CommonPluginInstallPath', V) then V := Fallback;
        AddHost(V, Product + ' ' + Keys[I]);
      end;
end;

{ Media Encoder (no registry key of its own on current versions) loads from the shared MediaCore folder. }
procedure DetectMediaEncoder();
var
  F: TFindRec;
begin
  if FindFirst(ExpandConstant('{commonpf64}\Adobe\Adobe Media Encoder*'), F) then
  try
    repeat
      if F.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0 then
        AddHost(ExpandConstant('{commonpf64}\Adobe\Common\Plug-ins\7.0\MediaCore'), Copy(F.Name, 7, 100));  { drop "Adobe " }
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

procedure DetectHosts();
begin
  SetArrayLength(HostPaths, 0);
  SetArrayLength(HostApps, 0);
  DetectPremiere('Premiere Pro');
  DetectPremiere('Premiere Pro (Beta)');
  DetectMediaEncoder();
  { The standard location, when it exists but nothing pointed to it }
  if DirExists(ExpandConstant('{commonpf64}\Adobe\Common\Plug-ins\7.0\MediaCore')) then
    AddHost(ExpandConstant('{commonpf64}\Adobe\Common\Plug-ins\7.0\MediaCore'), '');
end;

function TargetsFile(): String;
begin
  Result := ExpandConstant('{app}\plugin-targets.txt');
end;

procedure BrowseClick(Sender: TObject);
var
  D: String;
begin
  D := CustomEdit.Text;
  if BrowseForFolder(CustomMessage('HostsCustom'), D, False) then
  begin
    CustomEdit.Text := D;
    CustomCheck.Checked := True;
  end;
end;

{ ---------- wizard ---------- }
procedure InitializeWizard();
var
  I, Y: Integer;
  Info: TNewStaticText;
  Status: String;
begin
  DetectHosts();
  PrevTargets := GetPreviousData('PluginTargets', '');
  HostsPage := CreateCustomPage(wpSelectComponents, CustomMessage('HostsTitle'), CustomMessage('HostsSub'));
  Info := TNewStaticText.Create(HostsPage);
  Info.Parent := HostsPage.Surface;
  Info.Width := HostsPage.SurfaceWidth;
  Info.WordWrap := True;
  if GetArrayLength(HostPaths) = 0 then Info.Caption := CustomMessage('HostsNone')
  else Info.Caption := CustomMessage('HostsInfo');
  Y := Info.Top + ScaleY(44);
  SetArrayLength(HostChecks, GetArrayLength(HostPaths));
  for I := 0 to GetArrayLength(HostPaths) - 1 do
  begin
    { path verification: shown next to each folder }
    if DirExists(HostPaths[I]) then Status := CustomMessage('HostsFound') else Status := CustomMessage('HostsMissing');
    HostChecks[I] := TNewCheckBox.Create(HostsPage);
    HostChecks[I].Parent := HostsPage.Surface;
    HostChecks[I].Top := Y;
    HostChecks[I].Width := HostsPage.SurfaceWidth;
    HostChecks[I].Caption := HostPaths[I] + '   (' + Status + ')';
    if HostApps[I] <> '' then HostChecks[I].Caption := HostChecks[I].Caption + ' ' + FmtMessage(CustomMessage('HostsUsedBy'), [HostApps[I]]);
    HostChecks[I].Checked := DirExists(HostPaths[I]) and ((PrevTargets = '') or (Pos(Lowercase(HostPaths[I]) + ';', Lowercase(PrevTargets)) > 0));
    HostChecks[I].Enabled := DirExists(HostPaths[I]) or DirExists(ExtractFileDir(HostPaths[I]));
    Y := Y + ScaleY(24);
  end;
  CustomCheck := TNewCheckBox.Create(HostsPage);
  CustomCheck.Parent := HostsPage.Surface;
  CustomCheck.Top := Y + ScaleY(8);
  CustomCheck.Width := HostsPage.SurfaceWidth;
  CustomCheck.Caption := CustomMessage('HostsCustom');
  CustomEdit := TNewEdit.Create(HostsPage);
  CustomEdit.Parent := HostsPage.Surface;
  CustomEdit.Top := CustomCheck.Top + ScaleY(24);
  CustomEdit.Width := HostsPage.SurfaceWidth - ScaleX(90);
  CustomEdit.Text := GetPreviousData('PluginCustom', '');
  CustomCheck.Checked := CustomEdit.Text <> '';
  CustomBrowse := TNewButton.Create(HostsPage);
  CustomBrowse.Parent := HostsPage.Surface;
  CustomBrowse.Top := CustomEdit.Top - ScaleY(1);
  CustomBrowse.Left := CustomEdit.Width + ScaleX(10);
  CustomBrowse.Width := ScaleX(80);
  CustomBrowse.Height := ScaleY(23);
  CustomBrowse.Caption := SetupMessage(msgButtonWizardBrowse);
  CustomBrowse.OnClick := @BrowseClick;
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = HostsPage.ID) and not WizardIsComponentSelected('premiere');
end;

{ The chosen MediaCore folders, ';'-separated (also used by the silent update). }
function ChosenTargets(): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to GetArrayLength(HostChecks) - 1 do
    if HostChecks[I].Checked then Result := Result + HostPaths[I] + ';';
  if CustomCheck.Checked and (Trim(CustomEdit.Text) <> '') then
    Result := Result + RemoveBackslashUnlessRoot(Trim(CustomEdit.Text)) + ';';
  if (Result = '') and WizardSilent() then Result := PrevTargets;  { updates keep what was chosen before }
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  C: String;
begin
  Result := True;
  if (CurPageID = HostsPage.ID) and WizardIsComponentSelected('premiere') then
  begin
    C := Trim(CustomEdit.Text);
    if CustomCheck.Checked and (C <> '') and not DirExists(C) and not DirExists(ExtractFileDir(C)) then
    begin
      MsgBox(FmtMessage(CustomMessage('HostsBadCustom'), [C]), mbError, MB_OK);
      Result := False;
    end
    else if ChosenTargets() = '' then
    begin
      MsgBox(CustomMessage('HostsPickOne'), mbError, MB_OK);
      Result := False;
    end;
  end;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'PluginTargets', ChosenTargets());
  SetPreviousData(PreviousDataKey, 'PluginCustom', CustomEdit.Text);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  { The exporter file is locked while an Adobe host runs. }
  while WizardIsComponentSelected('premiere') and AdobeRunning() do
    if SuppressibleMsgBox(CustomMessage('AdobeRunning'), mbError, MB_RETRYCANCEL, IDCANCEL) = IDCANCEL then
    begin
      Result := CustomMessage('AdobeRunning');
      Exit;
    end;
end;

{ Copies the exporter into every chosen MediaCore folder and removes it from folders no longer chosen. }
procedure InstallPlugin();
var
  Targets, T, Old: String;
  P: Integer;
  Lines: TArrayOfString;
  I: Integer;
begin
  Targets := ChosenTargets();
  { remove from previous targets that were dropped }
  if LoadStringsFromFile(TargetsFile(), Lines) then
    for I := 0 to GetArrayLength(Lines) - 1 do
    begin
      Old := Trim(Lines[I]);
      if (Old <> '') and ((not WizardIsComponentSelected('premiere')) or (Pos(Lowercase(Old) + ';', Lowercase(Targets)) = 0)) then
      begin
        DeleteFile(Old + '\Reflekt\Reflekt.prm');
        RemoveDir(Old + '\Reflekt');
      end;
    end;
  DeleteFile(TargetsFile());
  if not WizardIsComponentSelected('premiere') then Exit;
  while Targets <> '' do
  begin
    P := Pos(';', Targets);
    T := Copy(Targets, 1, P - 1);
    Delete(Targets, 1, P);
    if T = '' then Continue;
    ForceDirectories(T + '\Reflekt');
    if CopyFile(ExpandConstant('{app}\plugin\Reflekt.prm'), T + '\Reflekt\Reflekt.prm', False) then
    begin
      SaveStringToFile(TargetsFile(), T + #13#10, True);
      Log('Exporter installed into ' + T + '\Reflekt');
    end
    else
      Log('Could not copy the exporter into ' + T + '\Reflekt');
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then InstallPlugin();
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Lines: TArrayOfString;
  I: Integer;
begin
  if CurUninstallStep = usUninstall then
    if LoadStringsFromFile(ExpandConstant('{app}\plugin-targets.txt'), Lines) then
      for I := 0 to GetArrayLength(Lines) - 1 do
        if Trim(Lines[I]) <> '' then
        begin
          DeleteFile(Trim(Lines[I]) + '\Reflekt\Reflekt.prm');
          RemoveDir(Trim(Lines[I]) + '\Reflekt');
        end;
end;
