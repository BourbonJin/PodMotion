#if Ver < EncodeVer(6,5,2)
  #error Inno Setup 6.5.2 or newer is required for the PNG wizard artwork.
#endif

#ifndef PayloadDir
  #error Pass /DPayloadDir=<validated release payload directory>
#endif
#ifndef RepoRoot
  #define RepoRoot ".."
#endif

[Setup]
AppId={{B48E2A5C-7D1F-49E3-9B6A-3D2C8E40F7A1}
AppName=PodMotion
AppVersion=0.3.9
AppCopyright=Copyright (C) 2026 BourbonJin and PodMotion contributors. GPL-3.0-only.
VersionInfoVersion=0.3.9.0
VersionInfoProductVersion=0.3.9.0
DefaultDirName={autopf}\PodMotion
DisableDirPage=yes
UsePreviousAppDir=no
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.19041
OutputDir={#RepoRoot}\build
OutputBaseFilename=PodMotion-Setup-x64
SetupIconFile={#RepoRoot}\resources\app.ico
WizardSmallImageFile={#RepoRoot}\resources\wizard-logo.png
WizardImageFile={#RepoRoot}\resources\wizard-side.png
UninstallDisplayIcon={app}\PodMotion.exe
Compression=lzma2
SetupLogging=yes
ShowLanguageDialog=auto

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Default.isl,ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
chinesesimplified.TaskDesktopIcon=创建 PodMotion 桌面快捷方式
english.TaskDesktopIcon=Create a PodMotion desktop shortcut
chinesesimplified.LaunchApp=立即启动 PodMotion 空间姿态中枢
english.LaunchApp=Launch PodMotion Spatial Motion Hub
chinesesimplified.AdapterTitle=选择物理 USB 蓝牙控制器
english.AdapterTitle=Select USB Bluetooth Controller
chinesesimplified.AdapterSub=选择 PodMotion 要使用的蓝牙控制器。
english.AdapterSub=Choose the Bluetooth controller PodMotion will use.
chinesesimplified.AdapterDropdownLabel=检测到的 USB 蓝牙控制器
english.AdapterDropdownLabel=Detected USB Bluetooth controllers
chinesesimplified.AdapterRescan=重新检测
english.AdapterRescan=Scan again
chinesesimplified.AdapterNoneFound=未检测到兼容的 USB 蓝牙控制器。请确认 Windows 蓝牙可用，或插入兼容的 USB 蓝牙适配器，再重新检测。
english.AdapterNoneFound=No compatible USB Bluetooth controller was detected. Check that Bluetooth is available in Windows, or connect a compatible USB Bluetooth adapter, then scan again.
chinesesimplified.AdapterScanFailed=读取蓝牙控制器列表失败，请重新检测。
english.AdapterScanFailed=Could not read the Bluetooth controller list. Scan again.
chinesesimplified.AdapterChoose=检测到多块蓝牙控制器，请选择一块再继续。
english.AdapterChoose=Multiple Bluetooth controllers were detected. Select one to continue.
chinesesimplified.ErrAdapterSelectionChanged=蓝牙控制器列表或选择已变更。请返回上一步，确认要使用的控制器后再安装。
english.ErrAdapterSelectionChanged=The Bluetooth controller list or selection has changed. Go back to confirm the controller before installing.
chinesesimplified.AdapterReady=蓝牙控制器
english.AdapterReady=Bluetooth controller
chinesesimplified.AdapterKeep=保留已配置的控制器
english.AdapterKeep=Keep the configured controller
chinesesimplified.AdapterBeforeInstall=切换驱动时蓝牙设备可能短暂断开。安装前可先断开蓝牙耳机和音箱，以减少驱动切换受阻的情况。
english.AdapterBeforeInstall=Bluetooth devices may briefly disconnect during the driver switch. Disconnect headphones and speakers before installing to reduce the chance of a restart.
chinesesimplified.TagVerified=已真机验证
english.TagVerified=Verified
chinesesimplified.TagStandard=标准 HCI
english.TagStandard=Standard HCI
chinesesimplified.ErrIncompleteState=检测到未完成的蓝牙后台安装记录，请先运行卸载程序或恢复原厂蓝牙工具后再安装。
english.ErrIncompleteState=An incomplete PodMotion backend record was detected. Run Uninstall or Restore OEM Bluetooth first before reinstalling.
chinesesimplified.ErrAdapterMismatch=已配置的蓝牙控制器与所选设备不同。请先完成原厂驱动恢复和卸载，再更换控制器。
english.ErrAdapterMismatch=The selected controller differs from the configured one. Restore the original driver and uninstall before changing controllers.
chinesesimplified.ErrWPodsConflict=检测到 WPods。请先退出并停用它，再重新运行安装程序。
english.ErrWPodsConflict=WPods was detected. Exit and disable it before running Setup again.
chinesesimplified.ErrUpgradeCheck=无法确定现有蓝牙后台状态。请查看安装日志。
english.ErrUpgradeCheck=Setup could not determine the current Bluetooth backend state. Check the setup log.
chinesesimplified.RecoverBackend=检测到未完成的安装或回滚。安装程序会先核验原厂蓝牙驱动，确认控制器正常后再重新安装后台。
english.RecoverBackend=Setup detected an interrupted installation or rollback. It will verify the original driver and controller before reinstalling the backend.
chinesesimplified.ErrUninstallReboot=原厂蓝牙恢复需要重启。已保留程序、服务和驱动备份。请重启 Windows 后再次卸载，以核验控制器并完成清理。
english.ErrUninstallReboot=Bluetooth recovery requires a restart. Setup kept the program, service and driver backups. Restart Windows and run Uninstall again to verify the controller and finish cleanup.
chinesesimplified.OemRestartTitle=重启后继续恢复蓝牙
english.OemRestartTitle=Restart to finish Bluetooth recovery
chinesesimplified.ErrNeedRebootOem=原厂蓝牙驱动恢复尚未完成，已保留驱动备份。请先重启 Windows，再运行安装程序以核验控制器。
english.ErrNeedRebootOem=Original Bluetooth driver recovery is pending. Driver backups are retained. Restart Windows and run Setup again to verify the controller.
chinesesimplified.ErrNeedRebootUsbip=签名 USB/IP 驱动已安装，请先重新启动 Windows，随后再次运行本安装程序完成激活。
english.ErrNeedRebootUsbip=Restart Windows and run this installer again to finish activating the signed USB/IP driver.
chinesesimplified.ErrUsbipFailed=无法校验或安装内置的签名 USB/IP 驱动依赖：
english.ErrUsbipFailed=The bundled signed USB/IP driver could not be verified or installed:
chinesesimplified.BluetoothPreparationTitle=准备蓝牙驱动
english.BluetoothPreparationTitle=Preparing Bluetooth
chinesesimplified.BluetoothPreparationDetail=正在校验所需的签名 USB/IP 驱动，必要时由向导安装。
english.BluetoothPreparationDetail=Setup is verifying the signed USB/IP drivers and will install them if needed.
chinesesimplified.BluetoothStartupTitle=启动蓝牙后台
english.BluetoothStartupTitle=Starting Bluetooth
chinesesimplified.BluetoothStartupDetail=正在等待 Windows 识别虚拟蓝牙。如果无法启动，向导会尝试恢复原厂驱动。
english.BluetoothStartupDetail=Setup is waiting for Windows to recognize the virtual Bluetooth adapter. If startup fails, Setup will try to restore the original driver.
chinesesimplified.ErrWPodsAppRunning=检测到另一款蓝牙接管工具（WPods）正在系统托盘运行。请先退出该程序，再点击「安装」。
english.ErrWPodsAppRunning=Another Bluetooth tool (WPods) is currently running in the system tray. Exit it from the tray first, then click Install again.
chinesesimplified.ErrInstallFailed=配置蓝牙传感器后台服务失败。
english.ErrInstallFailed=Bluetooth backend setup failed.
chinesesimplified.ErrInstallFinish=蓝牙后端尚未就绪，请按错误提示重试安装或完成恢复。
english.ErrInstallFinish=The Bluetooth backend is unavailable. Follow the error details to retry setup or finish recovery.
chinesesimplified.ErrUninstallRestore=蓝牙后台卸载未完成。已保留程序和恢复文件，请查看下方错误后重试。
english.ErrUninstallRestore=Bluetooth backend removal did not finish. The program and recovery files were kept. Check the details below and retry.

[Tasks]
Name: desktopicon; Description: "{cm:TaskDesktopIcon}"

[Files]
Source: "{#PayloadDir}\Setup-PodMotionRadio.ps1"; Flags: dontcopy
Source: "{#PayloadDir}\PodMotionRadioSetup.exe"; Flags: dontcopy
Source: "{#PayloadDir}\UsbipWin2.psd1"; Flags: dontcopy
Source: "{#PayloadDir}\usbip-win2\USBip-0.9.8.1-x64.exe"; Flags: dontcopy
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Excludes: "usbip-win2\*,EmergencyRestoreBluetooth.bat"; Flags: recursesubdirs ignoreversion

[INI]
Filename: "{app}\installed-client.ini"; Section: "Client"; Key: "Installed"; String: "1"; Flags: uninsdeletesection

[Icons]
Name: "{autoprograms}\PodMotion"; Filename: "{app}\PodMotion.exe"
Name: "{autoprograms}\PodMotion - Restore OEM Bluetooth"; Filename: "{app}\PodMotionRestore.exe"
Name: "{autodesktop}\PodMotion"; Filename: "{app}\PodMotion.exe"; Tasks: desktopicon
Name: "{autodesktop}\PodMotion - Restore OEM Bluetooth"; Filename: "{app}\PodMotionRestore.exe"

[Run]
Filename: "{app}\PodMotion.exe"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent; Check: ShouldOfferLaunch

[Code]
var
  AdapterPage: TWizardPage;
  BluetoothPreparationPage: TOutputMarqueeProgressWizardPage;
  BluetoothStartupPage: TOutputMarqueeProgressWizardPage;
  AdapterCombo: TNewComboBox;
  AdapterStatus: TNewStaticText;
  AdapterScanOK: Boolean;
  DetectedIds: array of String;
  ConfirmedAdapter: String;
  InstallAdapter: String;
  UpgradeMode: Boolean;
  MigrateLegacyMode: Boolean;
  RecoverLatchedMode: Boolean;
  BackendFailed: Boolean;
  OemRestartRequired: Boolean;
  LastScriptError: String;

procedure SplitPipeLine(const Line: String; var F0, F1, F2, F3: String);
var
  Rest: String;
  P: Integer;
begin
  F0 := ''; F1 := ''; F2 := ''; F3 := '';
  Rest := Line;
  P := Pos('|', Rest);
  if P = 0 then Exit;
  F0 := Copy(Rest, 1, P - 1);
  Delete(Rest, 1, P);
  P := Pos('|', Rest);
  if P = 0 then Exit;
  F1 := Copy(Rest, 1, P - 1);
  Delete(Rest, 1, P);
  P := Pos('|', Rest);
  if P = 0 then Exit;
  F2 := Copy(Rest, 1, P - 1);
  F3 := Copy(Rest, P + 1, Length(Rest) - P);
end;

function HasRegisteredBackend(): Boolean;
begin
  Result := RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\PodMotionRadio') or
    FileExists(ExpandConstant('{autopf}\PodMotion Backend\installing.flag')) or
    FileExists(ExpandConstant('{autopf}\PodMotion Backend\oem-reboot-required.flag'));
end;

function SelectedAdapterInstance(): String;
var
  Index: Integer;
begin
  Result := '';
  Index := AdapterCombo.ItemIndex;
  if (Index >= 0) and (Index < GetArrayLength(DetectedIds)) then
    Result := DetectedIds[Index];
end;

function ValidDetectedInstance(const Value: String): Boolean;
var
  I: Integer;
  Tail: String;
begin
  Result := False;
  if (Length(Value) < 23) or (Pos('USB\VID_', Value) <> 1) or
     (Copy(Value, 13, 5) <> '&PID_') then Exit;
  for I := 1 to Length(Value) do
    if Pos(Value[I], 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789\_&-.') = 0 then Exit;
  for I := 9 to 21 do
    if ((I < 13) or (I > 17)) and (Pos(Value[I], '0123456789ABCDEF') = 0) then Exit;
  Tail := Copy(Value, 22, Length(Value));
  if Copy(Tail, 1, 4) = '&MI_' then
  begin
    if Length(Tail) < 8 then Exit;
    for I := 5 to 6 do
      if Pos(Tail[I], '0123456789ABCDEF') = 0 then Exit;
    Delete(Tail, 1, 6);
  end;
  Result := (Length(Tail) > 1) and (Copy(Tail, 1, 1) = '\') and
    (Pos('\', Copy(Tail, 2, Length(Tail))) = 0);
end;

function AdapterSelectionProblem(): String;
begin
  Result := '';
  if not AdapterScanOK then
    Result := CustomMessage('AdapterScanFailed')
  else if GetArrayLength(DetectedIds) = 0 then
    Result := CustomMessage('AdapterNoneFound')
  else if SelectedAdapterInstance() = '' then
    Result := CustomMessage('AdapterChoose');
end;

procedure OnAdapterComboChange(Sender: TObject);
begin
  AdapterStatus.Caption := AdapterSelectionProblem();
end;

procedure ApplyAdapterList(const Lines: TArrayOfString; const Previous: String);
var
  I, Count, Selection: Integer;
  Inst, Policy, InfName, Friendly, Tag, Product: String;
begin
  Count := 0;
  Selection := -1;
  SetArrayLength(DetectedIds, 0);
  AdapterCombo.Items.Clear();

  for I := 0 to GetArrayLength(Lines) - 1 do
  begin
    SplitPipeLine(Trim(Lines[I]), Inst, Policy, InfName, Friendly);
    if not ValidDetectedInstance(Inst) then Continue;

    Product := Copy(Inst, 9, 4) + ':' + Copy(Inst, 18, 4);
    if Policy = 'mediatek' then Tag := CustomMessage('TagVerified')
    else Tag := CustomMessage('TagStandard');
    if Friendly = '' then Friendly := CustomMessage('AdapterReady');

    SetArrayLength(DetectedIds, Count + 1);
    DetectedIds[Count] := Inst;
    AdapterCombo.Items.Add(IntToStr(Count + 1) + '. ' + Friendly + ' (' + Product + ', ' + Tag + ')');
    if Inst = Previous then Selection := Count;
    Count := Count + 1;
  end;

  if Count = 1 then Selection := 0;
  AdapterCombo.Enabled := Count > 0;
  AdapterCombo.ItemIndex := Selection;
  OnAdapterComboChange(nil);
end;

procedure DiscoverAdapters();
var
  ToolExe, Previous: String;
  ExitCode: Integer;
  Output: TExecOutput;
begin
  Previous := SelectedAdapterInstance();
  ToolExe := ExpandConstant('{tmp}\PodMotionRadioSetup.exe');
  AdapterScanOK := False;
  ExitCode := -1;
  try
    if not FileExists(ToolExe) then ExtractTemporaryFile('PodMotionRadioSetup.exe');
    if ExecAndCaptureOutput(ToolExe, 'list-adapters', ExpandConstant('{tmp}'), SW_HIDE,
        ewWaitUntilTerminated, ExitCode, Output) then
      AdapterScanOK := (ExitCode = 0) and (not Output.Error);
    if not AdapterScanOK then Log('Bluetooth controller scan did not complete. Result: ' + IntToStr(ExitCode));
  except
    Log('Bluetooth controller scan failed: ' + GetExceptionMessage);
  end;

  if not AdapterScanOK then SetArrayLength(Output.StdOut, 0);
  ApplyAdapterList(Output.StdOut, Previous);
end;

procedure OnAdapterRescan(Sender: TObject);
begin
  DiscoverAdapters();
end;

procedure InitializeWizard();
var
  ComboLabel: TNewStaticText;
  RescanButton: TNewButton;
begin
  AdapterPage := CreateCustomPage(wpSelectTasks,
    CustomMessage('AdapterTitle'), CustomMessage('AdapterSub'));

  ComboLabel := TNewStaticText.Create(AdapterPage);
  ComboLabel.Parent := AdapterPage.Surface;
  ComboLabel.Caption := CustomMessage('AdapterDropdownLabel');

  AdapterCombo := TNewComboBox.Create(AdapterPage);
  AdapterCombo.Parent := AdapterPage.Surface;
  AdapterCombo.Top := ComboLabel.Height + ScaleY(8);
  AdapterCombo.Width := AdapterPage.SurfaceWidth;
  AdapterCombo.Style := csDropDownList;
  AdapterCombo.OnChange := @OnAdapterComboChange;

  RescanButton := TNewButton.Create(AdapterPage);
  RescanButton.Parent := AdapterPage.Surface;
  RescanButton.Top := AdapterCombo.Top + AdapterCombo.Height + ScaleY(12);
  RescanButton.Width := ScaleX(110);
  RescanButton.Height := ScaleY(24);
  RescanButton.Caption := CustomMessage('AdapterRescan');
  RescanButton.OnClick := @OnAdapterRescan;

  AdapterStatus := TNewStaticText.Create(AdapterPage);
  AdapterStatus.Parent := AdapterPage.Surface;
  AdapterStatus.Top := RescanButton.Top + RescanButton.Height + ScaleY(12);
  AdapterStatus.AutoSize := False;
  AdapterStatus.WordWrap := True;
  AdapterStatus.Width := AdapterPage.SurfaceWidth;
  AdapterStatus.Height := ScaleY(56);

  BluetoothPreparationPage := CreateOutputMarqueeProgressPage(
    CustomMessage('BluetoothPreparationTitle'), CustomMessage('BluetoothPreparationDetail'));
  BluetoothStartupPage := CreateOutputMarqueeProgressPage(
    CustomMessage('BluetoothStartupTitle'), CustomMessage('BluetoothStartupDetail'));

  if not HasRegisteredBackend() then DiscoverAdapters();
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = AdapterPage.ID) and
    (HasRegisteredBackend() or (AdapterScanOK and (GetArrayLength(DetectedIds) = 1)));
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID <> AdapterPage.ID then Exit;
  OnAdapterComboChange(nil);
  Result := AdapterStatus.Caption = '';
  if Result then ConfirmedAdapter := SelectedAdapterInstance();
end;

procedure AppendReadyMemo(var Memo: String; const Section, NewLine: String);
begin
  if Section = '' then Exit;
  if Memo <> '' then Memo := Memo + NewLine + NewLine;
  Memo := Memo + Section;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo,
  MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
var
  Controller: String;
  KeepAdapter: Boolean;
begin
  Controller := '';
  KeepAdapter := HasRegisteredBackend();
  if KeepAdapter then
    Controller := CustomMessage('AdapterKeep')
  else if SelectedAdapterInstance() <> '' then
    Controller := AdapterCombo.Items[AdapterCombo.ItemIndex];

  Result := '';
  AppendReadyMemo(Result, MemoUserInfoInfo, NewLine);
  AppendReadyMemo(Result, MemoDirInfo, NewLine);
  AppendReadyMemo(Result, MemoTypeInfo, NewLine);
  AppendReadyMemo(Result, MemoComponentsInfo, NewLine);
  AppendReadyMemo(Result, MemoGroupInfo, NewLine);
  AppendReadyMemo(Result, MemoTasksInfo, NewLine);
  if Controller <> '' then
    AppendReadyMemo(Result, CustomMessage('AdapterReady') + NewLine + Space + Controller, NewLine);
  if not KeepAdapter then
    AppendReadyMemo(Result, CustomMessage('AdapterBeforeInstall'), NewLine);
end;

function ConfirmInstallAdapter(): String;
var
  Previous, Selected: String;
begin
  InstallAdapter := '';
  Previous := SelectedAdapterInstance();
  DiscoverAdapters();
  Result := AdapterSelectionProblem();
  if Result <> '' then Exit;

  Selected := SelectedAdapterInstance();
  if ((Previous <> '') and (Selected <> Previous)) or
     ((GetArrayLength(DetectedIds) > 1) and (Selected <> ConfirmedAdapter)) then
  begin
    Result := CustomMessage('ErrAdapterSelectionChanged');
    Exit;
  end;
  InstallAdapter := Selected;
end;

function RecoveryFolder(): String;
begin
  Result := ExpandConstant('{autopf}\PodMotion Backend');
end;

procedure CloseRunningClient();
var
  ClientExe, LegacyExe: String;
  Wnd: HWND;
  QuitMsg: Cardinal;
  ExitCode: Integer;
begin
  Wnd := FindWindowByClassName('PodMotionClient');
  if Wnd <> 0 then
  begin
    QuitMsg := RegisterWindowMessage('PodMotion.Client.Quit');
    if QuitMsg <> 0 then
    begin
      PostMessage(Wnd, QuitMsg, 0, 0);
      Sleep(400);
    end;
  end;
  ClientExe := ExpandConstant('{app}\PodMotion.exe');
  if FileExists(ClientExe) then
    Exec(ClientExe, '--quit', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ExitCode);
  LegacyExe := ExpandConstant('{autopf}\AirPods DCS\AirPodsDcs.exe');
  if FileExists(LegacyExe) then
    Exec(LegacyExe, '--quit', ExtractFileDir(LegacyExe), SW_HIDE, ewWaitUntilTerminated, ExitCode);
end;

function RunBackendScript(const Script, Action, Extra: String): Integer;
var
  OutLog, CmdLine, Trimmed, ExplicitErr: String;
  Lines: TArrayOfString;
  ExitCode, I: Integer;
begin
  LastScriptError := '';
  ExplicitErr := '';
  OutLog := ExpandConstant('{tmp}\podmotion-' + Action + '.log');
  DeleteFile(OutLog);
  CmdLine := '/C ""' + ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe') +
    '" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + Script +
    '" -Action ' + Action + Extra + ' > "' + OutLog + '" 2>&1"';
  if Exec(ExpandConstant('{cmd}'), CmdLine, ExtractFileDir(Script), SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    Result := ExitCode
  else
    Result := -1;

  if FileExists(OutLog) and LoadStringsFromFile(OutLog, Lines) then
  begin
    for I := 0 to GetArrayLength(Lines) - 1 do
    begin
      Trimmed := Trim(Lines[I]);
      if Trimmed <> '' then
      begin
        Log('[' + Action + '] ' + Lines[I]);
        if Pos('PODMOTION_ERR: ', Trimmed) = 1 then
          ExplicitErr := Copy(Trimmed, 16, Length(Trimmed) - 15)
        else if ExplicitErr = '' then
          LastScriptError := Trimmed;
      end;
    end;
  end;
  if ExplicitErr <> '' then
    LastScriptError := ExplicitErr;
  Log(Action + ' returned ' + IntToStr(Result));
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Status, UpgradeCheck: Integer;
  TempScript, CheckExtra: String;
begin
  Result := '';
  UpgradeMode := False;
  MigrateLegacyMode := False;
  RecoverLatchedMode := False;
  BackendFailed := False;
  OemRestartRequired := False;
  if CompareText(WizardDirValue, ExpandConstant('{autopf}\PodMotion')) <> 0 then
  begin
    Result := 'Install PodMotion in its default Program Files directory.';
    Exit;
  end;

  ExtractTemporaryFile('Setup-PodMotionRadio.ps1');
  if not FileExists(ExpandConstant('{tmp}\PodMotionRadioSetup.exe')) then
    ExtractTemporaryFile('PodMotionRadioSetup.exe');
  ExtractTemporaryFile('UsbipWin2.psd1');
  ExtractTemporaryFile('USBip-0.9.8.1-x64.exe');
  TempScript := ExpandConstant('{tmp}\Setup-PodMotionRadio.ps1');

  CheckExtra := ' -ReplaceWPods';

  UpgradeCheck := RunBackendScript(TempScript, 'CheckUpgrade', CheckExtra);
  if UpgradeCheck = 10 then
    UpgradeMode := True
  else if UpgradeCheck = 11 then
    Result := CustomMessage('ErrIncompleteState')
  else if UpgradeCheck = 12 then
    Result := CustomMessage('ErrAdapterMismatch')
  else if UpgradeCheck = 13 then
    MigrateLegacyMode := True
  else if UpgradeCheck = 14 then
    Result := CustomMessage('ErrWPodsAppRunning')
  else if UpgradeCheck = 15 then
    Result := CustomMessage('ErrWPodsConflict')
  else if UpgradeCheck = 16 then
    RecoverLatchedMode := True
  else if UpgradeCheck = 17 then
  begin
    NeedsRestart := True;
    Result := CustomMessage('ErrNeedRebootOem');
  end
  else if UpgradeCheck <> 0 then
    Result := CustomMessage('ErrUpgradeCheck') + ' (' + IntToStr(UpgradeCheck) + ')' + #13#10 + LastScriptError;
  if Result <> '' then Exit;

  if (not UpgradeMode) and (not RecoverLatchedMode) then
  begin
    Result := ConfirmInstallAdapter();
    if Result <> '' then Exit;
  end;

  BluetoothPreparationPage.Show;
  try
    BluetoothPreparationPage.Animate;
    Status := RunBackendScript(TempScript, 'InstallUsbip', '');
  finally
    BluetoothPreparationPage.Hide;
  end;
  if Status = 3010 then
  begin
    NeedsRestart := True;
    Result := CustomMessage('ErrNeedRebootUsbip');
  end
  else if Status <> 0 then
    Result := CustomMessage('ErrUsbipFailed') + #13#10 + LastScriptError
  else
    CloseRunningClient();
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Script, Action, Options: String;
  Status: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  Script := ExpandConstant('{app}\Setup-PodMotionRadio.ps1');
  if UpgradeMode then
  begin
    Action := 'Update';
    Options := ' -BackendSource "' + ExpandConstant('{app}') + '"';
  end
  else if RecoverLatchedMode then
  begin
    Action := 'Install';
    Options := ' -RecoverLatched -ReplaceWPods';
    BluetoothStartupPage.SetText(CustomMessage('BluetoothStartupTitle'), CustomMessage('RecoverBackend'));
  end
  else
  begin
    Action := 'Install';
    Options := ' -AdapterInstance "' + InstallAdapter + '" -ReplaceWPods';
    if MigrateLegacyMode then Options := Options + ' -ReplaceLegacy';
  end;
  BluetoothStartupPage.Show;
  try
    BluetoothStartupPage.Animate;
    Status := RunBackendScript(Script, Action, Options);
  finally
    BluetoothStartupPage.Hide;
  end;
  if Status = 3010 then
  begin
    OemRestartRequired := True;
    SuppressibleMsgBox(CustomMessage('ErrNeedRebootOem'), mbInformation, MB_OK, IDOK);
  end
  else if Status <> 0 then
  begin
    BackendFailed := True;
    SuppressibleMsgBox(CustomMessage('ErrInstallFailed') + #13#10#13#10 + LastScriptError,
      mbCriticalError, MB_OK, IDOK);
  end;
end;

function NeedRestart(): Boolean;
begin
  Result := OemRestartRequired or FileExists(RecoveryFolder() + '\reboot-required.flag') or
            FileExists(RecoveryFolder() + '\oem-reboot-required.flag');
end;

function ShouldOfferLaunch(): Boolean;
begin
  Result := (not NeedRestart()) and (not BackendFailed);
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = wpFinished) and OemRestartRequired then
  begin
    WizardForm.FinishedHeadingLabel.Caption := CustomMessage('OemRestartTitle');
    WizardForm.FinishedLabel.Caption := CustomMessage('ErrNeedRebootOem');
  end
  else if (CurPageID = wpFinished) and BackendFailed then
  begin
    WizardForm.FinishedHeadingLabel.Caption := CustomMessage('ErrInstallFailed');
    WizardForm.FinishedLabel.Caption := CustomMessage('ErrInstallFinish');
  end;
end;

function GetCustomSetupExitCode(): Integer;
begin
  Result := 0;
  if OemRestartRequired then Result := 3010
  else if BackendFailed then Result := 20;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Root: String;
  Status: Integer;
begin
  if CurUninstallStep = usUninstall then
  begin
    { Inno has confirmed removal, and the files needed for recovery are still in place. }
    CloseRunningClient();
    Root := RecoveryFolder();
    if FileExists(Root + '\installation.json') or
       RegKeyExists(HKLM, 'SYSTEM\CurrentControlSet\Services\PodMotionRadio') then
    begin
      Status := RunBackendScript(Root + '\Setup-PodMotionRadio.ps1', 'Uninstall', '');
      if Status <> 0 then
      begin
        if Status = 3010 then
          SuppressibleMsgBox(CustomMessage('ErrUninstallReboot'), mbInformation, MB_OK, IDOK)
        else
          SuppressibleMsgBox(CustomMessage('ErrUninstallRestore') + #13#10 + LastScriptError, mbCriticalError, MB_OK, IDOK);
        Abort;
      end;
    end;
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'PodMotion');
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'AirPodsDCS');
  end;
end;
