#if VER < 0x06000000
#error Inno Setup 6.0 or newer is required.
#endif

function ExpandEnvironmentStringsW(lpSrc: string; lpDst: string; nSize: DWORD): DWORD;
  external 'ExpandEnvironmentStringsW@kernel32.dll stdcall';

var
  gTaskParamsParsed: Boolean;
  gHasExplicitStartupTasks: Boolean;
  gPreferAdminOnConflict: Boolean;
  gStartupStateSnapshotted: Boolean;
  gInitialStartupLinkExists: Boolean;
  gInitialStartupLinkActive: Boolean;
  gInitialAdminTaskInspected: Boolean;
  gInitialAdminTaskExists: Boolean;
  gInitialAdminTaskWorking: Boolean;
  gInitialAdminTaskEnabled: Boolean;
  gInitialAdminTaskNeedsUpdate: Boolean;
  gTasksPageInitialized: Boolean;
  gUpdatingStartupTasks: Boolean;
  gPrevAdminChecked: Boolean;
  gPrevTasksClickCheck: TNotifyEvent;

function StripOuterQuotes(const S: string): string;
begin
  Result := Trim(S);
  if (Length(Result) >= 2) and
     (((Result[1] = '"') and (Result[Length(Result)] = '"')) or
      ((Result[1] = '''') and (Result[Length(Result)] = ''''))) then
    Result := Copy(Result, 2, Length(Result) - 2);
end;

function ExpandEnvPath(const S: string): string;
var
  Src, Buf: string;
  Len: DWORD;
begin
  Result := S;
  if Pos('%', S) = 0 then
    Exit;
  Src := S;
  if IsWin64 then
  begin
    StringChangeEx(Src, '%ProgramFiles%', '%ProgramW6432%', True);
    StringChangeEx(Src, '%CommonProgramFiles%', '%CommonProgramW6432%', True);
  end;
  Len := ExpandEnvironmentStringsW(Src, '', 0);
  if Len > 1 then
  begin
    SetLength(Buf, Len);
    Len := ExpandEnvironmentStringsW(Src, Buf, Len);
    if (Len > 1) and (Len <= DWORD(Length(Buf))) then
      Result := Copy(Buf, 1, Len - 1);
  end;
end;

procedure ParseStartupTaskParams();
var
  I, SepPos: Integer;
  P, UpperP, Value, InfPath, Token: string;
  MentionsStartup, MentionsAdmin, PositiveStartup, PositiveAdmin: Boolean;
begin
  if gTaskParamsParsed then
    Exit;
  gTaskParamsParsed := True;
  gHasExplicitStartupTasks := False;
  gPreferAdminOnConflict := False;

  MentionsStartup := False;
  MentionsAdmin := False;
  PositiveStartup := False;
  PositiveAdmin := False;

  for I := 1 to ParamCount do
  begin
    P := ParamStr(I);
    UpperP := UpperCase(P);

    if Pos('/TASKS=', UpperP) = 1 then
    begin
      gHasExplicitStartupTasks := True;
    end
    else if Pos('/LOADINF=', UpperP) = 1 then
    begin
      InfPath := StripOuterQuotes(Copy(P, Length('/LOADINF=') + 1, MaxInt));
      if (InfPath <> '') and IniKeyExists('Setup', 'Tasks', InfPath) then
        gHasExplicitStartupTasks := True;
    end
    else if Pos('/MERGETASKS=', UpperP) = 1 then
    begin
      Value := StripOuterQuotes(Copy(P, Length('/MERGETASKS=') + 1, MaxInt));
      while Value <> '' do
      begin
        SepPos := Pos(',', Value);
        if SepPos > 0 then
        begin
          Token := Trim(Copy(Value, 1, SepPos - 1));
          Delete(Value, 1, SepPos);
        end
        else
        begin
          Token := Trim(Value);
          Value := '';
        end;

        Token := LowerCase(Token);
        if (Token = 'startupicon') or (Token = '*startupicon') then
        begin
          MentionsStartup := True;
          PositiveStartup := True;
        end
        else if Token = '!startupicon' then
        begin
          MentionsStartup := True;
        end
        else if (Token = 'adminstartuptask') or (Token = '*adminstartuptask') then
        begin
          MentionsAdmin := True;
          PositiveAdmin := True;
        end
        else if Token = '!adminstartuptask' then
        begin
          MentionsAdmin := True;
        end;
      end;

      if MentionsStartup or MentionsAdmin then
        gHasExplicitStartupTasks := True;
    end;
  end;

  if PositiveAdmin and (not PositiveStartup) then
    gPreferAdminOnConflict := True;
end;

function HasExplicitStartupTasksParam(): Boolean;
begin
  ParseStartupTaskParams();
  Result := gHasExplicitStartupTasks;
end;

function UseExistingStartupState(): Boolean;
begin
  Result := WizardSilent() and (not HasExplicitStartupTasksParam());
end;

function CheckStartupApprovedKey(const RootKey: Integer; const LinkName: string): Boolean;
var
  BinVal: AnsiString;
begin
  Result := True;
  if RegQueryBinaryValue(RootKey,
    'SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\StartupFolder',
    LinkName, BinVal) then
  begin
    if (Length(BinVal) >= 1) and ((Ord(BinVal[1]) and 1) <> 0) then
      Result := False;
  end;
end;

function IsStartupLinkApproved(const LinkName: string): Boolean;
begin
  if IsWin64 then
    Result := CheckStartupApprovedKey(HKLM64, LinkName) and CheckStartupApprovedKey(HKCU64, LinkName)
  else
    Result := CheckStartupApprovedKey(HKLM, LinkName) and CheckStartupApprovedKey(HKCU, LinkName);
end;

procedure InspectAdminStartupTask(const TaskName: string;
  var Inspected, Exists, Working, Enabled, NeedsUpdate: Boolean);
var
  Service, Folder, Task, Triggers, Trigger, Actions, Action: Variant;
  RawPath, ActionPath, ExpectedExe: string;
  HasOuterQuotes, HasEnabledTrigger: Boolean;
  I: Integer;
begin
  Inspected := False;
  Exists := False;
  Working := False;
  Enabled := False;
  NeedsUpdate := False;

  try
    Service := CreateOleObject('Schedule.Service');
    Service.Connect();
    Folder := Service.GetFolder('\');
    Inspected := True;

    Task := Folder.GetTask(TaskName);
    Exists := True;

    Enabled := Task.Enabled;
    if Enabled then
    begin
      HasEnabledTrigger := False;
      Triggers := Task.Definition.Triggers;
      for I := 1 to Triggers.Count do
      begin
        Trigger := Triggers.Item(I);
        if Trigger.Enabled then
        begin
          HasEnabledTrigger := True;
          Break;
        end;
      end;
      Enabled := HasEnabledTrigger;
    end;

    Actions := Task.Definition.Actions;
    if Actions.Count >= 1 then
    begin
      Action := Actions.Item(1);
      RawPath := Action.Path;
      RawPath := Trim(RawPath);
      HasOuterQuotes := (Length(RawPath) >= 2) and
        (((RawPath[1] = '"') and (RawPath[Length(RawPath)] = '"')) or
         ((RawPath[1] = '''') and (RawPath[Length(RawPath)] = '''')));
      ActionPath := ExpandEnvPath(StripOuterQuotes(RawPath));
      ExpectedExe := AddBackslash(WizardDirValue) + '{#MyAppExeName}';

      if (CompareText(ExtractFileName(ActionPath), '{#MyAppExeName}') = 0) and
         (FileExists(ActionPath) or (CompareText(ActionPath, ExpectedExe) = 0)) then
      begin
        Working := True;
        if (CompareText(ActionPath, ExpectedExe) <> 0) or
           ((Pos(' ', RawPath) > 0) and (not HasOuterQuotes)) then
          NeedsUpdate := True;
      end;
    end;
  except
    // If COM connected (Inspected = True), GetTask failure means task does not exist,
    // or a non-exec Action.Path access leaves Working = False.
    // If COM failed to connect (Inspected = False), leave task untouched on silent updates.
  end;
end;

procedure SnapshotStartupState();
begin
  if not gStartupStateSnapshotted then
  begin
    gInitialStartupLinkExists := FileExists(ExpandConstant('{commonstartup}\{#MyAppName}.lnk'));
    gInitialStartupLinkActive := gInitialStartupLinkExists and IsStartupLinkApproved('{#MyAppName}.lnk');
    InspectAdminStartupTask('Prismatik with Admin Rights',
      gInitialAdminTaskInspected, gInitialAdminTaskExists,
      gInitialAdminTaskWorking, gInitialAdminTaskEnabled, gInitialAdminTaskNeedsUpdate);
    gStartupStateSnapshotted := True;
  end;
end;

function ShouldCreateStartupIcon(): Boolean;
begin
  if UseExistingStartupState() then
    Result := gInitialStartupLinkActive
  else
    Result := WizardIsTaskSelected('startupicon');
end;

function ShouldDeleteStartupIcon(): Boolean;
begin
  if UseExistingStartupState() then
    Result := False
  else
    Result := not WizardIsTaskSelected('startupicon');
end;

function ShouldCreateOrUpdateAdminTask(): Boolean;
begin
  if UseExistingStartupState() then
    Result := gInitialAdminTaskInspected and gInitialAdminTaskExists and gInitialAdminTaskWorking and
      gInitialAdminTaskEnabled and gInitialAdminTaskNeedsUpdate and (not gInitialStartupLinkActive)
  else
    Result := WizardIsTaskSelected('adminstartuptask') and (not WizardIsTaskSelected('startupicon'));
end;

function ShouldDeleteAdminTask(): Boolean;
begin
  if UseExistingStartupState() then
    Result := gInitialAdminTaskInspected and gInitialAdminTaskExists and
      ((not gInitialAdminTaskWorking) or gInitialStartupLinkActive)
  else
    Result := (not WizardIsTaskSelected('adminstartuptask')) or WizardIsTaskSelected('startupicon');
end;

procedure StartupTasksClickCheck(Sender: TObject);
var
  StartupChecked, AdminChecked: Boolean;
begin
  if gPrevTasksClickCheck <> nil then
    gPrevTasksClickCheck(Sender);

  if gUpdatingStartupTasks then
    Exit;

  gUpdatingStartupTasks := True;
  try
    StartupChecked := WizardIsTaskSelected('startupicon');
    AdminChecked := WizardIsTaskSelected('adminstartuptask');

    if StartupChecked and AdminChecked then
    begin
      if not gPrevAdminChecked then
      begin
        WizardSelectTasks('!startupicon');
        StartupChecked := False;
      end
      else
      begin
        WizardSelectTasks('!adminstartuptask');
        AdminChecked := False;
      end;
    end;

    gPrevAdminChecked := AdminChecked;
  finally
    gUpdatingStartupTasks := False;
  end;
end;

procedure StartupTasksInitializeWizard();
begin
  gPrevTasksClickCheck := WizardForm.TasksList.OnClickCheck;
  WizardForm.TasksList.OnClickCheck := @StartupTasksClickCheck;
end;

procedure StartupTasksPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpSelectTasks then
  begin
    if not gTasksPageInitialized then
    begin
      gTasksPageInitialized := True;
      SnapshotStartupState();

      gUpdatingStartupTasks := True;
      try
        if not HasExplicitStartupTasksParam() then
        begin
          if gInitialStartupLinkActive then
            WizardSelectTasks('startupicon,!adminstartuptask')
          else if gInitialAdminTaskInspected and gInitialAdminTaskExists and
                  gInitialAdminTaskWorking and gInitialAdminTaskEnabled then
            WizardSelectTasks('!startupicon,adminstartuptask')
          else
            WizardSelectTasks('!startupicon,!adminstartuptask');
        end
        else if WizardIsTaskSelected('startupicon') and WizardIsTaskSelected('adminstartuptask') then
        begin
          if gPreferAdminOnConflict then
            WizardSelectTasks('!startupicon')
          else
            WizardSelectTasks('!adminstartuptask');
        end;
      finally
        gUpdatingStartupTasks := False;
      end;
    end;

    gPrevAdminChecked := WizardIsTaskSelected('adminstartuptask');
  end;
end;

procedure StartupTasksStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    SnapshotStartupState();
end;
