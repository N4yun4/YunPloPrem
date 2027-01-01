; File setup YunPloPrem. Dibuat lewat: .\build.ps1 setup
#define Root AddBackslash(SourcePath) + "..\"
#define Rilis Root + "rilis\YunPloPrem"
#ifndef Versi
  #error Jalankan lewat build.ps1 setup
#endif

[Setup]
; AppId tidak boleh berubah: versi baru mengenali pemasangan lama dari sini.
AppId={{6B0E6C0B-3C57-4B0E-9E0B-7C1B6D0F5A48}
AppName=YunPloPrem
AppVersion={#Versi}
AppVerName=YunPloPrem {#Versi}
AppPublisher=YunPloPrem
VersionInfoVersion={#Versi}
VersionInfoDescription=Setup YunPloPrem
; Dipasang untuk pengguna ini saja: tanpa hak admin, dan pengaturan bisa ditulis di samping program.
PrivilegesRequired=lowest
DefaultDirName={localappdata}\Programs\YunPloPrem
DisableDirPage=no
ShowLanguageDialog=yes
DisableProgramGroupPage=yes
SetupArchitecture=x64
ArchitecturesAllowed=x64os
MinVersion=10.0.19041
LicenseFile=PERJANJIAN.txt
SetupIconFile={#Root}src\app.ico
UninstallDisplayIcon={app}\YunPloPrem.exe
WizardStyle=modern dark windows11 hidebevels
WizardBackImageFile=latar.png
WizardSmallImageFile=ikon.png
WizardImageFile=samping.png
OutputDir={#Root}rilis
OutputBaseFilename=YunPloPrem-{#Versi}-setup
Compression=lzma2/max
SolidCompression=yes
LZMANumBlockThreads=4
CloseApplications=no

[Languages]
; Yang pertama dipakai kalau bahasa Windows tidak ada di sini.
Name: "en"; MessagesFile: "compiler:Default.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "id"; MessagesFile: "compiler:Default.isl,Indonesia.isl"
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "zh_hans"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "zh_hant"; MessagesFile: "compiler:Languages\ChineseTraditional.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "ko"; MessagesFile: "compiler:Languages\Korean.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "pt"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "de"; MessagesFile: "compiler:Languages\German.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"; LicenseFile: "PERJANJIAN.en.txt"
Name: "vi"; MessagesFile: "compiler:Default.isl,Vietnam.isl"; LicenseFile: "PERJANJIAN.en.txt"

#include "pesan.iss"

[Tasks]
Name: "desktop"; Description: "{cm:Pintasan}"

[Files]
; Pengaturan dan mesin yang sudah dibangun di PC pembuat tidak boleh ikut.
Source: "{#Rilis}\*"; DestDir: "{app}"; Excludes: "\pengaturan,\models\cache"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{autoprograms}\YunPloPrem"; Filename: "{app}\YunPloPrem.exe"
Name: "{autodesktop}\YunPloPrem"; Filename: "{app}\YunPloPrem.exe"; Tasks: desktop

[InstallDelete]
; Mesin AI dibangun ulang untuk versi baru.
Type: filesandordirs; Name: "{app}\models\cache"

[Run]
Filename: "{app}\YunPloPrem.exe"; Description: "{cm:Buka}"; Flags: postinstall nowait skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\bahasa.txt"
Type: filesandordirs; Name: "{app}\models\cache"
Type: dirifempty; Name: "{app}\models"
Type: dirifempty; Name: "{app}"

[Code]
const
  Kartu = 'SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}';

// Nama kartu NVIDIA yang terdaftar di Windows, dipisah baris. /UJIKARTU=nama menggantinya, untuk tests/uji_setup.py.
function KartuNvidia: String;
var
  Keys: TArrayOfString;
  I: Integer;
  Name: String;
begin
  Result := ExpandConstant('{param:ujikartu|}');
  if (Result = '') and RegGetSubkeyNames(HKLM64, Kartu, Keys) then
    for I := 0 to GetArrayLength(Keys) - 1 do
      if RegQueryStringValue(HKLM64, Kartu + '\' + Keys[I], 'DriverDesc', Name) and (Pos('NVIDIA', Uppercase(Name)) > 0) then
        Result := Result + Name + #13#10;
end;

function Peringatan: String;
var
  Cards: String;
  V: TWindowsVersion;
begin
  Result := '';
  Cards := KartuNvidia;
  if Pos('RTX', Cards) = 0 then
    Result := CustomMessage('TanpaRtx')
  else if (Pos('QUADRO', Uppercase(Cards)) > 0) or ((Pos('RTX 40', Cards) = 0) and (Pos('RTX 50', Cards) = 0)) then
    Result := CustomMessage('KartuLain') + #13#10 + Trim(Cards);
  GetWindowsVersionEx(V);
  if V.Build < 22000 then
  begin
    if Result <> '' then Result := Result + #13#10#13#10;
    Result := Result + CustomMessage('Windows10');
  end;
end;

function InitializeSetup: Boolean;
var
  S: String;
begin
  S := Peringatan;
  Log('Kartu NVIDIA: ' + KartuNvidia + 'Peringatan: ' + S);
  Result := (S = '') or (SuppressibleMsgBox(S + #13#10#13#10 + CustomMessage('Lanjutkan'), mbConfirmation, MB_YESNO, IDYES) = IDYES);
end;

// Program yang sedang berjalan tidak bisa dibuka untuk ditulisi.
function Dipakai(Dir: String): Boolean;
var
  I: Integer;
  F: String;
begin
  Result := False;
  for I := 0 to 1 do
  begin
    if I = 0 then F := 'YunPloPrem.exe' else F := 'yunploprem-cli.exe';
    F := AddBackslash(Dir) + F;
    if FileExists(F) then
      try
        TFileStream.Create(F, fmOpenReadWrite or fmShareExclusive).Free;
      except
        Result := True;
      end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if Dipakai(ExpandConstant('{app}')) then
    Result := CustomMessage('TutupPasang');
end;

function InitializeUninstall: Boolean;
begin
  Result := not Dipakai(ExpandConstant('{app}'));
  if not Result then
    SuppressibleMsgBox(CustomMessage('TutupCopot'), mbError, MB_OK, IDOK);
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Dir: String;
begin
  Dir := ExpandConstant('{app}\pengaturan');
  if (Step = usUninstall) and DirExists(Dir) then
    if SuppressibleMsgBox(CustomMessage('HapusPengaturan'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES then
      DelTree(Dir, True, True, True);
end;

// Bahasa yang dipilih di sini menjadi bahasa aplikasi, selama belum diganti di Pengaturan.
procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssPostInstall then
    SaveStringToFile(ExpandConstant('{app}\bahasa.txt'), ActiveLanguage, False);
end;
