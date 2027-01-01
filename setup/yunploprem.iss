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
Name: "id"; MessagesFile: "compiler:Default.isl,Indonesia.isl"

[Tasks]
Name: "desktop"; Description: "Buat pintasan di desktop"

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
Filename: "{app}\YunPloPrem.exe"; Description: "Buka YunPloPrem"; Flags: postinstall nowait skipifsilent

[UninstallDelete]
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
    Result := 'Kartu NVIDIA RTX tidak ditemukan di komputer ini. YunPloPrem bisa dipasang, tetapi tidak akan bisa merender.'
  else if (Pos('QUADRO', Uppercase(Cards)) > 0) or ((Pos('RTX 40', Cards) = 0) and (Pos('RTX 50', Cards) = 0)) then
    Result := 'Mode Kualitas dan Cepat memerlukan kartu RTX 40 atau 50. Di kartu ini YunPloPrem memakai mesin cadangan, RIFE. Kartu ini belum pernah diuji:' + #13#10 + Trim(Cards);
  GetWindowsVersionEx(V);
  if V.Build < 22000 then
  begin
    if Result <> '' then Result := Result + #13#10#13#10;
    Result := Result + 'YunPloPrem belum pernah diuji di Windows 10.';
  end;
end;

function InitializeSetup: Boolean;
var
  S: String;
begin
  S := Peringatan;
  Log('Kartu NVIDIA: ' + KartuNvidia + 'Peringatan: ' + S);
  Result := (S = '') or (SuppressibleMsgBox(S + #13#10#13#10 + 'Tetap lanjutkan pemasangan?', mbConfirmation, MB_YESNO, IDYES) = IDYES);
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
    Result := 'YunPloPrem sedang terbuka atau sedang merender. Tutup dulu, lalu jalankan Setup lagi.';
end;

function InitializeUninstall: Boolean;
begin
  Result := not Dipakai(ExpandConstant('{app}'));
  if not Result then
    SuppressibleMsgBox('YunPloPrem sedang terbuka atau sedang merender. Tutup dulu, lalu coba lagi.', mbError, MB_OK, IDOK);
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Dir: String;
begin
  Dir := ExpandConstant('{app}\pengaturan');
  if (Step = usUninstall) and DirExists(Dir) then
    if SuppressibleMsgBox('Hapus juga pengaturan, antrean, dan catatan render? Video hasil render tidak ikut dihapus.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES then
      DelTree(Dir, True, True, True);
end;
