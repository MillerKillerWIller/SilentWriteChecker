**Inspired by** https://github.com/ALEX8642/wearwarden


<img width="1132" height="868" alt="Unbenannt" src="https://github.com/user-attachments/assets/15e759ed-7a43-4936-9853-990d8ba8e9ac" />




# SilentWriteChecker

**Sprache:** Deutsch | [English version](README.md)

SilentWriteChecker ist ein schlankes Windows-Kommandozeilenwerkzeug zur Überwachung von SSD-Abnutzung, SMART-Gesundheitsdaten und Schreiblast. Es existiert in **zwei unabhängigen Implementierungen** – einer Rust-Variante unter `rust/` und einer C++-Variante unter `cpp/` – die dieselben Datenquellen nutzen, dasselbe JSON-Schema (`schema_version: 1`) ausgeben und sich über eine zentrale, fest verdrahtete Temp-Verzeichnisregel keinen globalen `%TEMP%`-Müll teilen.

Inspiriert ist das Projekt von [ALEX8642/wearwarden](https://github.com/ALEX8642/wearwarden). Der Code wurde vollständig eigenständig neu geschrieben; es wurden keine Quellen aus WearWarden übernommen.

---

## 1. Projektüberblick & Bezug zu WearWarden

WearWarden ist ein Windows-Dienst mit Tray-App, der Programme warnt, die im Hintergrund still SSD-Schreiblast erzeugen. SilentWriteChecker greift die inhaltliche Idee auf, ist aber als eigenständiges CLI für Momentaufnahmen (`scan`) und kurzfristige Beobachtung (`monitor`) neu entworfen.

### Aus der Referenz übernommen bzw. inspiriert

| Konzept | Umsetzung in SilentWriteChecker |
|---|---|
| Wear-Modell mit Referenz-Endurance (1-TB-SSD ≈ 600 TB) | `rated_tbw_bytes = 600000000000000` als konfigurierbare Referenz |
| Klasseneinteilung nach projizierter Jahresabnutzung | `fine` (< 1 %/Jahr), `worth_fixing` (1–10 %/Jahr), `urgent` (> 10 %/Jahr) |
| Anzeigeformat der Jahresabnutzung (`share_a_year`) | `<0.1%`, eine Nachkommastelle unter 1 %, ganzzahlig unter 100 %, sonst `over 100%` |
| Tages-/Volumen-Schwelle für Schreiblast | `daily_volume_alert_bytes = 50 GB` (Session-Schreibvolumen) |
| NVMe SMART Health Log Page 0x02 über `IOCTL_STORAGE_QUERY_PROPERTY` | auch ohne Adminrechte mit Handle-Desired-Access `0` lesbar (treiberabhängig) |
| Data-Units-Written → Lifetime-Bytes (`× 512000`) | NVMe-Lifetime-Schreibbytes und Wear-Berechnung |
| Top-Writer-Idee | Prozessliste nach Schreibvolumen/-rate sortiert (`GetProcessIoCounters`) |
| Datenschutzgrundsatz | Keine Dateiinhalte, keine Dateinamen, keine Netzwerkübertragung, lokale Reports |
| Ausgeprägte Fehlerpfade | Status `unsupported`, `privilege_required`, `error`, `unavailable` statt stiller Fehlwerte |

### Eigenständig gelöst (nicht aus WearWarden)

- **CLI statt Dienst/Tray-App:** Kommandos `scan`, `monitor`, `config`, `temp-path`; kein Windows-Dienst, kein Tray, kein Community-Index.
- **Kein ETW-/Per-File-Tracking:** Stattdessen prozessweite I/O-Zähler (`GetProcessIoCounters`) und disk-kumulative Schreibzähler (`IOCTL_DISK_PERFORMANCE`).
- **SATA-SMART über `IOCTL_ATA_PASS_THROUGH`** inklusive Parser für die 30 Attributslots und Prüfung der ATA-SMART-Checksumme.
- **Volume-/Free-Space-Zuordnung** (`VOLUME_DISK_EXTENTS`, `GetDiskFreeSpaceExW`).
- **Alert-Engine** für SMART-Critical-Warning, Temperatur, Endurance, Wear-Prognose, Session-Schreibvolumen und Prozess-Schreibrate.
- **Einheitliches JSON-/Text-Export-Schema** über beide Sprachen hinweg, Config-Datei, Dateilogging, zentraler Temp-Resolver mit Pfad-Guard.

---

## 2. Architektur & Dateistruktur

```text
SilentWriteChecker/
├── README.md                 # diese Datei (Deutsch)
├── README.en.md              # englische Version
├── rust/                     # Stufe 1: Rust-Implementierung (0 externe Crates)
│   ├── Cargo.toml
│   ├── Cargo.lock
│   ├── README.md             # variantspezifische Detaildoku
│   ├── bin/silentwritechecker.exe
│   └── src/
│       ├── main.rs           # CLI, Arg-Parser, scan/monitor/config/temp-path
│       ├── collector.rs      # Disk-, SMART-, Telemetrie-, Volume-, Prozess-Erfassung + Session
│       ├── wear.rs           # Wear-Modell und Klassifizierung
│       ├── alerts.rs         # Alert-Regeln
│       ├── report.rs         # JSON-/Textreport, Export, LIMITATIONS
│       ├── config.rs         # Konfiguration laden/schreiben/validieren
│       ├── temp_path.rs      # zentraler Temp-Resolver (festes Literal)
│       ├── log.rs            # Dateilogger
│       ├── json.rs           # eigener JSON-Writer/Parser
│       ├── sys.rs            # Win32-FFI (kernel32, advapi32, ntdll)
│       └── util.rs           # Zeit-, Größen- und Ratenformatierung
├── cpp/                      # Stufe 2: C++20-Implementierung (keine externen Libs)
│   ├── README.md             # variantspezifische Detaildoku
│   ├── build.ps1             # Build + optional Tests (MSVC, /W4 /WX)
│   ├── build/                # Build-Ausgabe (silentwritechecker.exe, tests.exe, obj/)
│   ├── tests/tests.cpp       # Assert-basierte Unit-/Integrationstests
│   └── src/
│       ├── main.cpp          # CLI, Arg-Parser, scan/monitor/config/temp-path
│       ├── collector.hpp/.cpp# Disk-, SMART-, Telemetrie-, Volume-, Prozess-Erfassung + Session
│       ├── wear.hpp/.cpp     # Wear-Modell und Klassifizierung
│       ├── alerts.hpp/.cpp   # Alert-Regeln
│       ├── report.hpp/.cpp   # JSON-/Textreport, Export, LIMITATIONS
│       ├── config.hpp/.cpp   # Konfiguration
│       ├── temp_path.hpp/.cpp# zentraler Temp-Resolver + Pfad-Guard
│       ├── log.hpp/.cpp      # Dateilogger
│       ├── json.hpp/.cpp     # eigener JSON-Writer/Parser
│       ├── win.hpp/.cpp      # Win32-Wrapper (Handles, IOCTLs, Prozesse, Token)
│       ├── util.hpp/.cpp     # Zeit-, Größen- und Ratenformatierung
│       └── types.hpp         # gemeinsame Datenstrukturen/Konstanten
└── TEMP/                     # einziger erlaubter temporärer Arbeitsbereich
    ├── config.json           # Default-Konfiguration (wird bei Bedarf angelegt)
    ├── reports/              # JSON-/Textreports
    └── logs/silentwritechecker.log
```

### Datenfluss

1. **Collector** öffnet `\\.\PhysicalDriveN` mit Desired Access `0` (nur Lese-Metadaten), liest Gerätebeschreibung, Seek-Penalty (SSD-Erkennung), Größe, Telemetrie und – je nach Bustyp – NVMe- oder SATA-SMART.
2. **Parser** wandeln NVMe-Log-Page bzw. ATA-SMART-Tabelle in strukturierte Felder; die ATA-Checksumme wird als `checksum_valid` ausgewiesen, ohne Daten zu verwerfen.
3. **Session** berechnet Deltas/Raten gegenüber der vorherigen Probe (nur `monitor`), führt Session-Summen und die Alert-Historie (max. 200 Einträge).
4. **Wear** projiziert die Schreiblast auf die Referenz-Endurance und klassifiziert sie.
5. **Alerts** bewerten SMART, Temperatur, Endurance, Wear-Prognose, Session-Volumen und Prozess-Schreibraten.
6. **Report** erzeugt JSON und/oder Text unter `<TEMP>\reports`; **Logger** schreibt nach `<TEMP>\logs\silentwritechecker.log`.

### Zentrale Temp-Regel

Der Temp-Root ist als Literal fest codiert und **ignoriert** `%TEMP%`, `%TMP%` und `%TMPDIR%`:

```text
G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP
```

- Standardpfade: `<TEMP>\config.json`, `<TEMP>\reports\`, `<TEMP>\logs\silentwritechecker.log`.
- `--config`- und `--out-dir`-Pfade werden lexikalisch normalisiert und müssen innerhalb dieses Temp-Roots liegen; sonst bricht das Programm mit Exit-Code 1 ab (z. B. `refusing path outside workspace TEMP (...)`).
- Die Build-Skripte/Aufrufe setzen zusätzlich `TEMP`, `TMP`, `TMPDIR` (und bei Rust `CARGO_TARGET_DIR`) auf diesen Ordner, damit auch Compiler und Testläufe nichts in `%TEMP%` schreiben.

---

## 3. CLI-Kommandos & Flags

```text
silentwritechecker scan    [--config <path>] [--out-dir <dir>] [--format json|text|both] [--quiet]
silentwritechecker monitor [--config <path>] [--out-dir <dir>] [--format json|text|both] [--interval <secs>] [--iterations <n>] [--quiet]
silentwritechecker config  [--config <path>] [--reset]
silentwritechecker temp-path
silentwritechecker --help | --version
```

| Kommando / Flag | Bedeutung |
|---|---|
| `scan` | Einmalige Momentaufnahme; schreibt `scan-<impl>-<YYYYMMDD-HHMMSS>.{json,txt}` und `latest-scan-<impl>.{json,txt}` (`<impl>` = `rust` bzw. `cpp`). Ohne `--quiet` wird der Textreport auf stdout ausgegeben, mit `--quiet` nur die geschriebenen Dateipfade. |
| `monitor` | Wiederholte Proben; schreibt nach jeder Probe `monitor-<impl>.{json,txt}` (überschrieben) und gibt ohne `--quiet` eine Statuszeile samt Alerts aus. |
| `config` | Lädt die Konfiguration (legt Defaults an, falls nicht vorhanden) und gibt Pfad, Status (`created with defaults` / `loaded`) und JSON aus. |
| `config --reset` | Überschreibt die Konfigurationsdatei mit den Defaultwerten und zeigt sie an. |
| `temp-path` | Gibt den festen Temp-Root aus und stellt sicher, dass er existiert. |
| `-h`, `--help` | Zeigt die Usage-Hilfe. |
| `-V`, `--version` | Gibt `SilentWriteChecker 1.0.0 (Rust|cpp)` aus. |
| `--config <path>` | Alternative Konfigurationsdatei (muss im Temp-Root liegen); gilt für `scan`, `monitor`, `config`. |
| `--out-dir <dir>` | Alternatives Report-Verzeichnis (muss im Temp-Root liegen); gilt für `scan`, `monitor`. |
| `--format json\|text\|both` | Überschreibt `report_format` für diesen Lauf (nur `scan`/`monitor`). |
| `--interval <secs>` | Überschreibt `monitor_interval_secs` (0.2–3600; nur `monitor`). |
| `--iterations <n>` | Anzahl der Monitor-Proben; `0` (Default) läuft bis zum Abbruch (nur `monitor`). |
| `--quiet` | Unterdrückt Textreport/Statuszeilen auf stdout; nur Dateipfade (nur `scan`/`monitor`). |
| `--reset` | Setzt die Konfiguration auf Defaults zurück (nur `config`). |

Fehler werden als `error: <Meldung>` auf stderr ausgegeben; der Exit-Code ist dann `1`.

### Beispiele (PowerShell)

```powershell
# Umgebung konsequent auf den Projekt-TEMP-Ordner zeigen lassen
$root = 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
$env:TEMP = "$root\TEMP"; $env:TMP = "$root\TEMP"; $env:TMPDIR = "$root\TEMP"

$exe = "$root\rust\bin\silentwritechecker.exe"   # oder "$root\cpp\build\silentwritechecker.exe"

# Hilfe / Version / Temp-Pfad
& $exe --help
& $exe --version
& $exe temp-path

# Einmal-Scan (Textreport + Dateien) bzw. still nur Dateipfade
& $exe scan
& $exe scan --quiet --format json

# Monitor: 5 Proben im Abstand von 2 Sekunden, Reports nach TEMP\alt-reports
& $exe monitor --iterations 5 --interval 2 --out-dir "$root\TEMP\alt-reports"

# Konfiguration anzeigen / zurücksetzen
& $exe config
& $exe config --reset --config "$root\TEMP\custom-config.json"

# Monitor endlos (Abbruch mit Strg+C)
& $exe monitor --interval 2
```

### Ausgabedateien

| Lauf | Dateien unter `<TEMP>\reports\` |
|---|---|
| `scan` | `scan-rust-<stamp>.json/.txt`, `latest-scan-rust.json/.txt` bzw. `scan-cpp-<stamp>...`, `latest-scan-cpp...` |
| `monitor` | `monitor-rust.json/.txt` bzw. `monitor-cpp.json/.txt` (nach jeder Probe aktualisiert) |

Das JSON-Schema ist zwischen Rust und C++ identisch (gleiche Schlüssel, Reihenfolge und Typen). Beide Varianten schreiben außerdem in `<TEMP>\logs\silentwritechecker.log` (Zeilenformat `<ISO-UTC> [LEVEL] <Meldung>`).

---

## 4. Konfiguration

Datei: `<TEMP>\config.json` (wird beim ersten Lauf mit Defaults erzeugt). Unbekannte Schlüssel und ungültige Werte führen zu einem Fehler mit Exit-Code 1.

| Schlüssel | Default | Bedeutung / Validierung |
|---|---|---|
| `rated_tbw_bytes` | `600000000000000` | Referenz-Endurance einer 1-TB-SSD (600 TB); > 0 |
| `daily_volume_alert_bytes` | `50000000000` | Schwelle für `SESSION_WRITE_VOLUME_HIGH` (50 GB); > 0 |
| `process_write_rate_alert_bytes_per_sec` | `50000000.0` | Schwelle für `PROCESS_WRITE_RATE_HIGH` (50 MB/s); > 0 |
| `temp_warn_c` | `70.0` | Temperatur-Warnschwelle in °C; `0 < temp_warn_c < temp_crit_c` |
| `temp_crit_c` | `80.0` | Temperatur-Kritischschwelle in °C |
| `endurance_warn_percent` | `80.0` | Endurance-Warnschwelle in %; `0 < endurance_warn_percent < endurance_crit_percent <= 200` |
| `endurance_crit_percent` | `95.0` | Endurance-Kritischschwelle in % |
| `monitor_interval_secs` | `2.0` | Monitor-Intervall in Sekunden; 0.2–3600 |
| `max_processes` | `15` | Maximal gelistete Prozesse im Report; 1–1000 |
| `report_format` | `"both"` | `json`, `text` oder `both` |
| `log_level` | `"info"` | `debug`, `info`, `warn` oder `error` |

Beispiel:

```json
{
  "rated_tbw_bytes": 600000000000000,
  "daily_volume_alert_bytes": 50000000000,
  "process_write_rate_alert_bytes_per_sec": 50000000.00,
  "temp_warn_c": 70.00,
  "temp_crit_c": 80.00,
  "endurance_warn_percent": 80.00,
  "endurance_crit_percent": 95.00,
  "monitor_interval_secs": 2.00,
  "max_processes": 15,
  "report_format": "both",
  "log_level": "info"
}
```

---

## 5. Build & Tests

### Rust (`rust/`)

Voraussetzungen: Rust-Toolchain mit MSVC-Target (`stable-x86_64-pc-windows-msvc`), keine externen Crates, `--offline` genügt.

```powershell
$root = 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
$env:TEMP = "$root\TEMP"; $env:TMP = "$root\TEMP"; $env:TMPDIR = "$root\TEMP"
$env:CARGO_TARGET_DIR = "$root\TEMP\cargo-target"
$env:RUSTFLAGS = '-D warnings'

Set-Location "$root\rust"
cargo test --offline
cargo build --release --offline
New-Item -ItemType Directory -Force .\bin | Out-Null
Copy-Item -Force "$env:CARGO_TARGET_DIR\release\silentwritechecker.exe" .\bin\silentwritechecker.exe
```

- `/W4`-äquivalent: `RUSTFLAGS='-D warnings'` lässt Build und Tests bei jeder Warnung fehlschlagen (0 Warnungen).
- Ergebnis: `rust\bin\silentwritechecker.exe` (Release, gestrippt) sowie `rust\src\**` mit Unit-Tests (u. a. NVMe-/ATA-Parser, ATA-Checksumme, Wear-Klassen, Alerts, Config, JSON, Pfad-Guard, Reports).
- Alle temporären Build-Artefakte landen in `TEMP\cargo-target`.

### C++ (`cpp/`)

Voraussetzungen: MSVC-Toolchain (Visual Studio 2022, `cl.exe`, hier 14.44) und Windows SDK (hier 10.0.26100.0). Keine externen Bibliotheken; `build.ps1` findet Compiler und SDK automatisch und setzt `TEMP`/`TMP`/`TMPDIR` selbst auf `<root>\TEMP`.

```powershell
Set-Location 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
powershell -NoProfile -ExecutionPolicy Bypass -File .\cpp\build.ps1 -RunTests
# optional: .\cpp\build.ps1 -Clean   (löscht cpp\build)
```

- Compilerflags: `/nologo /EHsc /std:c++20 /W4 /WX /O2 /utf-8 /MT`, Bibliotheken `kernel32.lib`, `advapi32.lib` (`RtlGetVersion` wird dynamisch aus `ntdll.dll` geladen).
- `/W4 /WX` erzwingt 0 Warnungen; der Build bricht bei jeder Warnung ab.
- Ergebnisse: `cpp\build\silentwritechecker.exe` und `cpp\build\tests.exe` (Tests laufen mit `-RunTests` direkt mit; einzeln: `.\cpp\build\tests.exe`).
- Objektdateien und Response-Dateien liegen unter `cpp\build\obj\` bzw. `cpp\build\` – nie in `%TEMP%`.

---

## 6. Datenquellen & Metriken

Alle Rohdaten werden über Win32-APIs gelesen; es werden keine Dateiinhalte gelesen und keine Daten übertragen.

| Quelle | Win32-Zugriff | Gelieferte Felder |
|---|---|---|
| **NVMe SMART** | `IOCTL_STORAGE_QUERY_PROPERTY`, `StorageDeviceProtocolSpecificProperty` (49), `ProtocolTypeNvme` (3), `NVMeDataTypeLogPage` (2), Log Page `0x02` (512 Byte) | `critical_warning`, `temperature_c` (Kelvin − 273,15), `percentage_used`, `data_units_written`, `lifetime_writes_bytes = data_units_written × 512000`, `power_on_hours`, `power_cycles`, `unsafe_shutdowns`, `media_errors` |
| **SATA/ATA SMART** | `IOCTL_ATA_PASS_THROUGH` mit `ATA_PASS_THROUGH_EX` (48 Byte) + 512-Byte-Datenpuffer, Kommando `SMART READ DATA` (`0xB0`, Features `0xD0`) | 30 Attributslots (ID, Name, Value, Worst, Raw 48 Bit); abgeleitet: `temperature_c` (Attr 194, Low-Byte 1–125), `percentage_used = 100 − raw` (Attr 231, nur `raw ≤ 100`), `lifetime_writes_bytes = raw × 512` (Attr 241), `power_on_hours` (Attr 9), `power_cycles` (Attr 12); `checksum_valid` |
| **Disk-Telemetrie** | `IOCTL_DISK_PERFORMANCE` (seit Boot kumulativ) | `bytes_read_total`, `bytes_written_total`, `read_count`, `write_count`; im `monitor` zusätzlich Deltas und Raten zur vorherigen Probe |
| **Disk-Identität** | `IOCTL_STORAGE_QUERY_PROPERTY` (`StorageDeviceProperty`, `StorageDeviceSeekPenaltyProperty`), `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX` | Modell, Firmware, Seriennummer, Bustyp (`SATA`, `NVMe`, `USB`, …), `is_ssd`, `size_bytes` |
| **Volumes** | `GetLogicalDrives`, `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`, `GetDiskFreeSpaceExW` | Laufwerksbuchstabe, Disk-Index, Extent-Anzahl, Größe, freier Platz, Belegung |
| **Prozesse** | Toolhelp32-Snapshot, `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)`, `GetProcessIoCounters` | PID, Name, gelesene/geschriebene Bytes; Deltas und Schreibrate ab der zweiten Probe; nicht öffnene Prozesse werden als `processes_inaccessible` gezählt |
| **Host** | `GetComputerNameW`, `GetUserNameW`, `RtlGetVersion`, Token-Elevation (`TokenElevation`) | Rechnername, Benutzer, Windows-Version, `elevated`, Prozess-ID |

### SMART-Statuswerte

`smart.status` ist einer von `ok`, `unsupported`, `privilege_required`, `error`; `smart.source` ist `nvme`, `ata` oder `unavailable`. Nicht unterstützte Bustypen (z. B. USB-Bridges, RAID, virtuell) liefern `unsupported` mit Erklärung, ohne Adminrechte liefert SATA-SMART `privilege_required` (Fehler 5 / `ERROR_ACCESS_DENIED`).

### ATA-SMART-Checksumme

Byte 511 eines ATA-SMART-READ-DATA-Logs ist das 8-Bit-Zweierkomplement der Summe der Bytes 0–510; eine gültige Tabelle summiert sich also modulo 256 zu 0. SilentWriteChecker berechnet daraus:

- `smart.checksum_valid`: `true` oder `false` bei ATA-SMART, `null` bei NVMe und nicht verfügbaren SMART-Daten.
- Eine **ungültige Checksumme verwirft keine Daten**: alle parsebaren Attribute bleiben erhalten. Der Zustand wird im Textreport (`checksum INVALID (data kept)` bzw. `checksum valid`) und als Warnung im Log (`disk N: ATA SMART checksum is invalid; parsed data was kept`) ausgewiesen.
- Beide Implementierungen haben Unit-Tests für gültige und ungültige Checksumme (Daten bleiben bei Korruption des Checksummen-Bytes vollständig erhalten).

---

## 7. Wear-Berechnung

Eingaben pro Laufwerk:

- `lifetime_writes_bytes` – aus NVMe-Log-Page (`data_units_written × 512000`) oder ATA-Attribut 241 (`raw × 512`), sonst `null`.
- `power_on_hours` – NVMe-Log-Page bzw. ATA-Attribut 9.
- `percentage_used` – Herstellerwert: NVMe `percentage_used` bzw. ATA `100 − raw` aus Attribut 231 (`drive_percentage_used` im JSON).
- `rated_tbw_bytes` – Referenz-Endurance aus der Konfiguration (Default 600 TB).
- Beobachtete Schreibrate – nur im `monitor` ab der zweiten Probe.

Formeln:

```text
endurance_used_percent   = lifetime_writes_bytes / rated_tbw_bytes × 100
lifetime_avg_bytes_per_day = lifetime_writes_bytes / power_on_hours × 24
projected_bytes_per_day  = observed_write_rate × 86400        (monitor, Probe ≥ 2)
                           oder lifetime_avg_bytes_per_day    (scan / erste Probe)
percent_per_year         = projected_bytes_per_day × 365 × 100 / rated_tbw_bytes
```

Klassen (`wear.class`):

| Klasse | Kriterium (`percent_per_year`) |
|---|---|
| `fine` | `< 1 %` pro Jahr |
| `worth_fixing` | `1 %` bis `10 %` pro Jahr |
| `urgent` | `> 10 %` pro Jahr |
| `unknown` | keine Projektion möglich (z. B. keine Lifetime-Werte oder HDD) |

`share_a_year` formatiert `percent_per_year` wie folgt: `< 0.1 %` → `<0.1%`; `< 1 %` → eine Nachkommastelle (abgerundet, z. B. `0.9%`); `< 100 %` → ganzzahlig gerundet (z. B. `6%`); `≥ 100 %` → `over 100%`; keine Projektion → `n/a`.

`projection_basis` sagt, woher die Projektion stammt: `observed_session_rate` (gemessene Monitor-Rate), `lifetime_average` (historischer Durchschnitt aus Lifetime-Writes und Power-On-Hours), `none` (keine Daten) oder `not_applicable` (kein SSD-Medium).

### Zwei getrennte Endurance-Basen

- `wear.endurance_used_percent` vergleicht die Lifetime-Schreibbytes linear mit der **Referenz-TBW** (600 TB).
- `smart.percentage_used` / `wear.drive_percentage_used` ist der **Herstellerwert** aus der Laufwerks-Firmware (NAND-/P/E-basiert) und kann deutlich abweichen.

Beispiel (NVMe Disk 2, CT1000P3PSSD8): 72,47 TB Lifetime-Writes, 16.318 Power-On-Hours, Hersteller-`percentage_used` 34 %, Referenz 600 TB:

```text
lifetime_avg_bytes_per_day = 72,47e12 / 16.318 × 24       ≈ 106,58 GB/Tag
percent_per_year           = 106,58e9 × 365 × 100 / 600e12 ≈ 6,48 %/Jahr  -> Klasse worth_fixing, share_a_year "6%"
endurance_used_percent     = 72,47 / 600 × 100             ≈ 12,08 %
```

Das ist kein Rechenfehler, sondern die unterschiedliche Basis: 12,08 % gegen die 600-TB-Referenz (woraus 6,48 %/Jahr projiziert werden) gegenüber 34 % Herstellerabnutzung aus der Firmware.

### Alerts

| Code | Schwere | Auslöser |
|---|---|---|
| `SMART_CRITICAL_WARNING` | critical | NVMe Critical Warning Bits ≠ 0 |
| `SMART_TEMPERATURE_WARNING` / `_CRITICAL` | warning / critical | Temperatur ≥ `temp_warn_c` / `temp_crit_c` |
| `ENDURANCE_NVME_USED_WARNING` / `_CRITICAL` | warning / critical | Hersteller-`percentage_used` ≥ `endurance_warn_percent` / `endurance_crit_percent` |
| `MEDIA_ERRORS` | warning | NVMe Media Errors > 0 |
| `ENDURANCE_BUDGET_WARNING` / `_CRITICAL` | warning / critical | `endurance_used_percent` ≥ `endurance_warn_percent` / `endurance_crit_percent` |
| `WEAR_PROJECTION_WORTH_FIXING` / `_URGENT` | warning / critical | Wear-Klasse `worth_fixing` / `urgent` bei vorhandener Projektion |
| `SESSION_WRITE_VOLUME_HIGH` | warning | Session-Schreibvolumen ≥ `daily_volume_alert_bytes` |
| `PROCESS_WRITE_RATE_HIGH` | warning | Prozess-Schreibrate ≥ `process_write_rate_alert_bytes_per_sec` (nur bei Messintervall > 0) |

---

## 8. Bekannte Grenzen

- **Kein ETW-/Per-File-Tracking:** Es wird nicht erfasst, welche Dateien geschrieben werden; nur Disk- und Prozess-Gesamtzähler.
- **`GetProcessIoCounters` umfasst das Gesamt-I/O** eines Prozesses (Datei, Gerät, Netzwerk), nicht ausschließlich Disk-Schreibvorgänge.
- **Polling:** Prozess- und Telemetriewerte sind Momentaufnahmen; sehr kurzlebige Prozesse zwischen zwei Proben können fehlen. Prozess-Deltas gibt es erst ab der zweiten Monitor-Probe.
- **`IOCTL_DISK_PERFORMANCE` zählt seit dem Boot** und wird beim Neustart zurückgesetzt; die Session-Summe ist nicht identisch mit einem Kalendertag.
- **SATA-SMART benötigt Administratorrechte** (`IOCTL_ATA_PASS_THROUGH` mit Lese-/Schreibzugriff); ohne Erhöhung bleibt `status = privilege_required`.
- **NVMe-SMART** über Log Page 0x02 ist treiberabhängig; auf manchen Systemen ist `IOCTL_STORAGE_QUERY_PROPERTY` dafür nicht verfügbar (`unsupported` / `error`).
- **USB-Bridges, RAID-Controller und virtuelle Laufwerke** liefern häufig keine SMART-Daten oder ungenaue Telemetrie.
- **ATA-Attribute sind herstellerabhängig:** Einheiten von Attribut 241 (LBA-Größe), Temperaturkodierung in 194 und Bedeutung von 231 können variieren; die Parser behandeln Plausibilitätsgrenzen konservativ und erfinden keine Werte.
- **Lifetime-Schreibwerte** gibt es nur, wo SMART sie meldet (NVMe Data Units Written bzw. ATA-Attribut 241).
- **Checksumme wird ausgewiesen, nicht erzwungen:** Bei defekter Firmware-Checksumme bleiben die Daten nutzbar, das Feld `checksum_valid` steht auf `false`.
- **Keine Historie über Prozessläufe hinweg:** Alert-Historie und Session-Werte leben nur im Speicher des laufenden `monitor` (max. 200 Alert-Einträge); Reports werden nicht persistiert aggregiert.
- **Windows-only:** Die Implementierungen nutzen Win32-APIs (`kernel32`, `advapi32`, `ntdll`); der Temp-Root ist fest auf den Workspace-Pfad `G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP` verdrahtet.
- **`monitor` endlos** läuft bis zum manuellen Abbruch (Strg+C); mit `--iterations N` endet es nach N Proben.

---

## 9. Referenzen

- Referenzprojekt: [ALEX8642/wearwarden](https://github.com/ALEX8642/wearwarden) (MIT-Lizenz) – Inspiration für Wear-Modell, Schwellenlogik und Datenquellen.
- Variantenspezifische Details: [`rust/README.md`](rust/README.md) und [`cpp/README.md`](cpp/README.md).
- Englische Fassung dieser Datei: [`README.en.md`](README.en.md).



# SilentWriteChecker

**Language:** [Deutsche Version](README.md) | English

SilentWriteChecker is a lean Windows command-line tool for monitoring SSD wear, SMART health data and write load. It ships as **two independent implementations** – a Rust variant under `rust/` and a C++ variant under `cpp/` – that use the same data sources, emit the same JSON schema (`schema_version: 1`) and share a central, hard-wired temp directory rule so neither of them produces global `%TEMP%` clutter.

The project is inspired by [ALEX8642/wearwarden](https://github.com/ALEX8642/wearwarden). All code was written independently from scratch; no source files were copied from WearWarden.

---

## 1. Project Overview & Relation to WearWarden

WearWarden is a Windows service with a tray app that warns when programs silently waste SSD writes in the background. SilentWriteChecker adopts the core idea but is newly designed as a standalone CLI for snapshots (`scan`) and short-term observation (`monitor`).

### Adopted from / inspired by the reference

| Concept | Implementation in SilentWriteChecker |
|---|---|
| Wear model with reference endurance (1 TB SSD ≈ 600 TB) | `rated_tbw_bytes = 600000000000000` as configurable reference |
| Classification by projected yearly wear | `fine` (< 1 %/yr), `worth_fixing` (1–10 %/yr), `urgent` (> 10 %/yr) |
| Display format for yearly wear (`share_a_year`) | `<0.1%`, one decimal below 1 %, integer below 100 %, otherwise `over 100%` |
| Daily/volume threshold for write load | `daily_volume_alert_bytes = 50 GB` (session write volume) |
| NVMe SMART Health Log Page 0x02 via `IOCTL_STORAGE_QUERY_PROPERTY` | readable without admin rights using handle desired access `0` (driver-dependent) |
| Data Units Written → lifetime bytes (`× 512000`) | NVMe lifetime write bytes and wear calculation |
| Top-writer idea | Process list sorted by write volume/rate (`GetProcessIoCounters`) |
| Privacy principle | No file contents, no file names, no network transfer, local reports only |
| Explicit error paths | Status `unsupported`, `privilege_required`, `error`, `unavailable` instead of silent bogus values |

### Independently solved (not from WearWarden)

- **CLI instead of service/tray app:** commands `scan`, `monitor`, `config`, `temp-path`; no Windows service, no tray, no community index.
- **No ETW / per-file tracking:** instead per-process I/O counters (`GetProcessIoCounters`) and disk-cumulative write counters (`IOCTL_DISK_PERFORMANCE`).
- **SATA SMART via `IOCTL_ATA_PASS_THROUGH`** including the parser for the 30 attribute slots and ATA SMART checksum validation.
- **Volume/free-space mapping** (`VOLUME_DISK_EXTENTS`, `GetDiskFreeSpaceExW`).
- **Alert engine** for SMART critical warning, temperature, endurance, wear projection, session write volume and per-process write rate.
- **Unified JSON/text export schema** across both languages, config file, file logging, central temp resolver with path guard.

---

## 2. Architecture & File Structure

```text
SilentWriteChecker/
├── README.md                 # German version
├── README.en.md              # this file (English)
├── rust/                     # Stage 1: Rust implementation (0 external crates)
│   ├── Cargo.toml
│   ├── Cargo.lock
│   ├── README.md             # variant-specific detailed docs
│   ├── bin/silentwritechecker.exe
│   └── src/
│       ├── main.rs           # CLI, arg parser, scan/monitor/config/temp-path
│       ├── collector.rs      # disk, SMART, telemetry, volume, process collection + session
│       ├── wear.rs           # wear model and classification
│       ├── alerts.rs         # alert rules
│       ├── report.rs         # JSON/text report, export, LIMITATIONS
│       ├── config.rs         # load/write/validate configuration
│       ├── temp_path.rs      # central temp resolver (fixed literal)
│       ├── log.rs            # file logger
│       ├── json.rs           # own JSON writer/parser
│       ├── sys.rs            # Win32 FFI (kernel32, advapi32, ntdll)
│       └── util.rs           # time, size and rate formatting
├── cpp/                      # Stage 2: C++20 implementation (no external libs)
│   ├── README.md             # variant-specific detailed docs
│   ├── build.ps1             # build + optional tests (MSVC, /W4 /WX)
│   ├── build/                # build output (silentwritechecker.exe, tests.exe, obj/)
│   ├── tests/tests.cpp       # assert-based unit/integration tests
│   └── src/
│       ├── main.cpp          # CLI, arg parser, scan/monitor/config/temp-path
│       ├── collector.hpp/.cpp# disk, SMART, telemetry, volume, process collection + session
│       ├── wear.hpp/.cpp     # wear model and classification
│       ├── alerts.hpp/.cpp   # alert rules
│       ├── report.hpp/.cpp   # JSON/text report, export, LIMITATIONS
│       ├── config.hpp/.cpp   # configuration
│       ├── temp_path.hpp/.cpp# central temp resolver + path guard
│       ├── log.hpp/.cpp      # file logger
│       ├── json.hpp/.cpp     # own JSON writer/parser
│       ├── win.hpp/.cpp      # Win32 wrapper (handles, IOCTLs, processes, token)
│       ├── util.hpp/.cpp     # time, size and rate formatting
│       └── types.hpp         # shared data structures/constants
└── TEMP/                     # the only permitted temporary workspace
    ├── config.json           # default configuration (created on demand)
    ├── reports/              # JSON/text reports
    └── logs/silentwritechecker.log
```

### Data flow

1. **Collector** opens `\\.\PhysicalDriveN` with desired access `0` (metadata only), reads device description, seek penalty (SSD detection), size, telemetry and – depending on bus type – NVMe or SATA SMART data.
2. **Parsers** turn the NVMe log page or ATA SMART table into structured fields; the ATA checksum is reported as `checksum_valid` without discarding data.
3. **Session** computes deltas/rates against the previous sample (`monitor` only), keeps session totals and the alert history (max. 200 entries).
4. **Wear** projects the write load onto the reference endurance and classifies it.
5. **Alerts** evaluate SMART, temperature, endurance, wear projection, session volume and per-process write rates.
6. **Report** produces JSON and/or text under `<TEMP>\reports`; the **logger** writes to `<TEMP>\logs\silentwritechecker.log`.

### Central temp rule

The temp root is hard-coded as a literal and **ignores** `%TEMP%`, `%TMP%` and `%TMPDIR%`:

```text
G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP
```

- Default paths: `<TEMP>\config.json`, `<TEMP>\reports\`, `<TEMP>\logs\silentwritechecker.log`.
- `--config` and `--out-dir` paths are lexically normalized and must resolve inside this temp root; otherwise the program exits with code 1 (e.g. `refusing path outside workspace TEMP (...)`).
- The build scripts/invocations additionally point `TEMP`, `TMP`, `TMPDIR` (and `CARGO_TARGET_DIR` for Rust) at this folder so compilers and test runs never write into `%TEMP%` either.

---

## 3. CLI Commands & Flags

```text
silentwritechecker scan    [--config <path>] [--out-dir <dir>] [--format json|text|both] [--quiet]
silentwritechecker monitor [--config <path>] [--out-dir <dir>] [--format json|text|both] [--interval <secs>] [--iterations <n>] [--quiet]
silentwritechecker config  [--config <path>] [--reset]
silentwritechecker temp-path
silentwritechecker --help | --version
```

| Command / flag | Meaning |
|---|---|
| `scan` | One-shot snapshot; writes `scan-<impl>-<YYYYMMDD-HHMMSS>.{json,txt}` and `latest-scan-<impl>.{json,txt}` (`<impl>` = `rust` or `cpp`). Without `--quiet` the text report is printed to stdout; with `--quiet` only the written file paths are printed. |
| `monitor` | Repeated samples; writes `monitor-<impl>.{json,txt}` (overwritten) after each sample and prints a status line with alerts unless `--quiet` is given. |
| `config` | Loads the configuration (creates defaults if missing) and prints path, status (`created with defaults` / `loaded`) and JSON. |
| `config --reset` | Overwrites the configuration file with defaults and prints it. |
| `temp-path` | Prints the fixed temp root and ensures it exists. |
| `-h`, `--help` | Shows usage help. |
| `-V`, `--version` | Prints `SilentWriteChecker 1.0.0 (Rust|cpp)`. |
| `--config <path>` | Alternative configuration file (must be inside the temp root); applies to `scan`, `monitor`, `config`. |
| `--out-dir <dir>` | Alternative report directory (must be inside the temp root); applies to `scan`, `monitor`. |
| `--format json\|text\|both` | Overrides `report_format` for this run (`scan`/`monitor` only). |
| `--interval <secs>` | Overrides `monitor_interval_secs` (0.2–3600; `monitor` only). |
| `--iterations <n>` | Number of monitor samples; `0` (default) runs until interrupted (`monitor` only). |
| `--quiet` | Suppresses text report/status lines on stdout; prints only file paths (`scan`/`monitor` only). |
| `--reset` | Resets the configuration to defaults (`config` only). |

Errors are printed as `error: <message>` on stderr and the exit code is `1`.

### Examples (PowerShell)

```powershell
# Consistently point the environment at the project TEMP folder
$root = 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
$env:TEMP = "$root\TEMP"; $env:TMP = "$root\TEMP"; $env:TMPDIR = "$root\TEMP"

$exe = "$root\rust\bin\silentwritechecker.exe"   # or "$root\cpp\build\silentwritechecker.exe"

# Help / version / temp path
& $exe --help
& $exe --version
& $exe temp-path

# One-shot scan (text report + files) or quiet with file paths only
& $exe scan
& $exe scan --quiet --format json

# Monitor: 5 samples 2 seconds apart, reports into TEMP\alt-reports
& $exe monitor --iterations 5 --interval 2 --out-dir "$root\TEMP\alt-reports"

# Show / reset configuration
& $exe config
& $exe config --reset --config "$root\TEMP\custom-config.json"

# Endless monitor (stop with Ctrl+C)
& $exe monitor --interval 2
```

### Output files

| Run | Files under `<TEMP>\reports\` |
|---|---|
| `scan` | `scan-rust-<stamp>.json/.txt`, `latest-scan-rust.json/.txt` or `scan-cpp-<stamp>...`, `latest-scan-cpp...` |
| `monitor` | `monitor-rust.json/.txt` or `monitor-cpp.json/.txt` (updated after each sample) |

The JSON schema is identical between Rust and C++ (same keys, order and types). Both variants also write to `<TEMP>\logs\silentwritechecker.log` (line format `<ISO UTC> [LEVEL] <message>`).

---

## 4. Configuration

File: `<TEMP>\config.json` (created with defaults on first run). Unknown keys and invalid values cause an error with exit code 1.

| Key | Default | Meaning / validation |
|---|---|---|
| `rated_tbw_bytes` | `600000000000000` | Reference endurance of a 1 TB SSD (600 TB); > 0 |
| `daily_volume_alert_bytes` | `50000000000` | Threshold for `SESSION_WRITE_VOLUME_HIGH` (50 GB); > 0 |
| `process_write_rate_alert_bytes_per_sec` | `50000000.0` | Threshold for `PROCESS_WRITE_RATE_HIGH` (50 MB/s); > 0 |
| `temp_warn_c` | `70.0` | Temperature warning threshold in °C; `0 < temp_warn_c < temp_crit_c` |
| `temp_crit_c` | `80.0` | Temperature critical threshold in °C |
| `endurance_warn_percent` | `80.0` | Endurance warning threshold in %; `0 < endurance_warn_percent < endurance_crit_percent <= 200` |
| `endurance_crit_percent` | `95.0` | Endurance critical threshold in % |
| `monitor_interval_secs` | `2.0` | Monitor interval in seconds; 0.2–3600 |
| `max_processes` | `15` | Maximum number of processes listed in the report; 1–1000 |
| `report_format` | `"both"` | `json`, `text` or `both` |
| `log_level` | `"info"` | `debug`, `info`, `warn` or `error` |

Example:

```json
{
  "rated_tbw_bytes": 600000000000000,
  "daily_volume_alert_bytes": 50000000000,
  "process_write_rate_alert_bytes_per_sec": 50000000.00,
  "temp_warn_c": 70.00,
  "temp_crit_c": 80.00,
  "endurance_warn_percent": 80.00,
  "endurance_crit_percent": 95.00,
  "monitor_interval_secs": 2.00,
  "max_processes": 15,
  "report_format": "both",
  "log_level": "info"
}
```

---

## 5. Build & Tests

### Rust (`rust/`)

Prerequisites: Rust toolchain with the MSVC target (`stable-x86_64-pc-windows-msvc`); no external crates, so `--offline` is sufficient.

```powershell
$root = 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
$env:TEMP = "$root\TEMP"; $env:TMP = "$root\TEMP"; $env:TMPDIR = "$root\TEMP"
$env:CARGO_TARGET_DIR = "$root\TEMP\cargo-target"
$env:RUSTFLAGS = '-D warnings'

Set-Location "$root\rust"
cargo test --offline
cargo build --release --offline
New-Item -ItemType Directory -Force .\bin | Out-Null
Copy-Item -Force "$env:CARGO_TARGET_DIR\release\silentwritechecker.exe" .\bin\silentwritechecker.exe
```

- `/W4` equivalent: `RUSTFLAGS='-D warnings'` makes builds and tests fail on any warning (0 warnings).
- Result: `rust\bin\silentwritechecker.exe` (release, stripped) plus `rust\src\**` with unit tests (NVMe/ATA parsers, ATA checksum, wear classes, alerts, config, JSON, path guard, reports).
- All temporary build artifacts go to `TEMP\cargo-target`.

### C++ (`cpp/`)

Prerequisites: MSVC toolchain (Visual Studio 2022, `cl.exe`, 14.44 here) and Windows SDK (10.0.26100.0 here). No external libraries; `build.ps1` locates compiler and SDK automatically and sets `TEMP`/`TMP`/`TMPDIR` to `<root>\TEMP` itself.

```powershell
Set-Location 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
powershell -NoProfile -ExecutionPolicy Bypass -File .\cpp\build.ps1 -RunTests
# optional: .\cpp\build.ps1 -Clean   (removes cpp\build)
```

- Compiler flags: `/nologo /EHsc /std:c++20 /W4 /WX /O2 /utf-8 /MT`, libraries `kernel32.lib`, `advapi32.lib` (`RtlGetVersion` is loaded dynamically from `ntdll.dll`).
- `/W4 /WX` enforces 0 warnings; the build fails on any warning.
- Results: `cpp\build\silentwritechecker.exe` and `cpp\build\tests.exe` (tests run directly with `-RunTests`; standalone: `.\cpp\build\tests.exe`).
- Object files and response files live under `cpp\build\obj\` and `cpp\build\` – never in `%TEMP%`.

---

## 6. Data Sources & Metrics

All raw data is read through Win32 APIs; no file contents are read and no data is uploaded.

| Source | Win32 access | Fields provided |
|---|---|---|
| **NVMe SMART** | `IOCTL_STORAGE_QUERY_PROPERTY`, `StorageDeviceProtocolSpecificProperty` (49), `ProtocolTypeNvme` (3), `NVMeDataTypeLogPage` (2), log page `0x02` (512 bytes) | `critical_warning`, `temperature_c` (Kelvin − 273.15), `percentage_used`, `data_units_written`, `lifetime_writes_bytes = data_units_written × 512000`, `power_on_hours`, `power_cycles`, `unsafe_shutdowns`, `media_errors` |
| **SATA/ATA SMART** | `IOCTL_ATA_PASS_THROUGH` with `ATA_PASS_THROUGH_EX` (48 bytes) + 512-byte data buffer, command `SMART READ DATA` (`0xB0`, features `0xD0`) | 30 attribute slots (ID, name, value, worst, raw 48-bit); derived: `temperature_c` (attr 194, low byte 1–125), `percentage_used = 100 − raw` (attr 231, only `raw ≤ 100`), `lifetime_writes_bytes = raw × 512` (attr 241), `power_on_hours` (attr 9), `power_cycles` (attr 12); `checksum_valid` |
| **Disk telemetry** | `IOCTL_DISK_PERFORMANCE` (cumulative since boot) | `bytes_read_total`, `bytes_written_total`, `read_count`, `write_count`; in `monitor` additionally deltas and rates against the previous sample |
| **Disk identity** | `IOCTL_STORAGE_QUERY_PROPERTY` (`StorageDeviceProperty`, `StorageDeviceSeekPenaltyProperty`), `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX` | model, firmware, serial number, bus type (`SATA`, `NVMe`, `USB`, …), `is_ssd`, `size_bytes` |
| **Volumes** | `GetLogicalDrives`, `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`, `GetDiskFreeSpaceExW` | drive letter, disk index, extent count, size, free space, usage |
| **Processes** | Toolhelp32 snapshot, `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)`, `GetProcessIoCounters` | PID, name, bytes read/written; deltas and write rate from the second sample on; processes that cannot be opened are counted in `processes_inaccessible` |
| **Host** | `GetComputerNameW`, `GetUserNameW`, `RtlGetVersion`, token elevation (`TokenElevation`) | computer name, user, Windows version, `elevated`, process ID |

### SMART status values

`smart.status` is one of `ok`, `unsupported`, `privilege_required`, `error`; `smart.source` is `nvme`, `ata` or `unavailable`. Unsupported bus types (e.g. USB bridges, RAID, virtual) return `unsupported` with an explanation; without admin rights SATA SMART returns `privilege_required` (error 5 / `ERROR_ACCESS_DENIED`).

### ATA SMART checksum

Byte 511 of an ATA SMART READ DATA log is the 8-bit two's complement of the sum of bytes 0–510; a valid table therefore sums to 0 modulo 256. SilentWriteChecker derives:

- `smart.checksum_valid`: `true` or `false` for ATA SMART, `null` for NVMe and unavailable SMART data.
- An **invalid checksum never discards data**: every parseable attribute is kept. The state is shown in the text report (`checksum INVALID (data kept)` or `checksum valid`) and logged as a warning (`disk N: ATA SMART checksum is invalid; parsed data was kept`).
- Both implementations have unit tests for a valid and an invalid checksum (corrupting the checksum byte leaves all data intact).

---

## 7. Wear Calculation

Inputs per drive:

- `lifetime_writes_bytes` – from the NVMe log page (`data_units_written × 512000`) or ATA attribute 241 (`raw × 512`), otherwise `null`.
- `power_on_hours` – NVMe log page or ATA attribute 9.
- `percentage_used` – manufacturer value: NVMe `percentage_used` or ATA `100 − raw` from attribute 231 (`drive_percentage_used` in JSON).
- `rated_tbw_bytes` – reference endurance from the configuration (default 600 TB).
- Observed write rate – only in `monitor`, from the second sample on.

Formulas:

```text
endurance_used_percent     = lifetime_writes_bytes / rated_tbw_bytes × 100
lifetime_avg_bytes_per_day = lifetime_writes_bytes / power_on_hours × 24
projected_bytes_per_day    = observed_write_rate × 86400        (monitor, sample ≥ 2)
                             or lifetime_avg_bytes_per_day     (scan / first sample)
percent_per_year           = projected_bytes_per_day × 365 × 100 / rated_tbw_bytes
```

Classes (`wear.class`):

| Class | Criterion (`percent_per_year`) |
|---|---|
| `fine` | `< 1 %` per year |
| `worth_fixing` | `1 %` to `10 %` per year |
| `urgent` | `> 10 %` per year |
| `unknown` | no projection possible (e.g. no lifetime values or HDD) |

`share_a_year` formats `percent_per_year` as follows: `< 0.1 %` → `<0.1%`; `< 1 %` → one decimal (floored, e.g. `0.9%`); `< 100 %` → rounded integer (e.g. `6%`); `≥ 100 %` → `over 100%`; no projection → `n/a`.

`projection_basis` states where the projection comes from: `observed_session_rate` (measured monitor rate), `lifetime_average` (historical average from lifetime writes and power-on hours), `none` (no data) or `not_applicable` (not an SSD medium).

### Two separate endurance bases

- `wear.endurance_used_percent` compares lifetime write bytes linearly against the **reference TBW** (600 TB).
- `smart.percentage_used` / `wear.drive_percentage_used` is the **manufacturer value** from drive firmware (NAND/P/E based) and can differ significantly.

Example (NVMe Disk 2, CT1000P3PSSD8): 72.47 TB lifetime writes, 16,318 power-on hours, manufacturer `percentage_used` 34 %, reference 600 TB:

```text
lifetime_avg_bytes_per_day = 72.47e12 / 16,318 × 24       ≈ 106.58 GB/day
percent_per_year           = 106.58e9 × 365 × 100 / 600e12 ≈ 6.48 %/year  -> class worth_fixing, share_a_year "6%"
endurance_used_percent     = 72.47 / 600 × 100             ≈ 12.08 %
```

This is not an arithmetic bug but a difference in basis: 12.08 % against the 600 TB reference (from which 6.48 %/year is projected) versus 34 % manufacturer wear from firmware.

### Alerts

| Code | Severity | Trigger |
|---|---|---|
| `SMART_CRITICAL_WARNING` | critical | NVMe critical warning bits ≠ 0 |
| `SMART_TEMPERATURE_WARNING` / `_CRITICAL` | warning / critical | temperature ≥ `temp_warn_c` / `temp_crit_c` |
| `ENDURANCE_NVME_USED_WARNING` / `_CRITICAL` | warning / critical | manufacturer `percentage_used` ≥ `endurance_warn_percent` / `endurance_crit_percent` |
| `MEDIA_ERRORS` | warning | NVMe media errors > 0 |
| `ENDURANCE_BUDGET_WARNING` / `_CRITICAL` | warning / critical | `endurance_used_percent` ≥ `endurance_warn_percent` / `endurance_crit_percent` |
| `WEAR_PROJECTION_WORTH_FIXING` / `_URGENT` | warning / critical | wear class `worth_fixing` / `urgent` when a projection exists |
| `SESSION_WRITE_VOLUME_HIGH` | warning | session write volume ≥ `daily_volume_alert_bytes` |
| `PROCESS_WRITE_RATE_HIGH` | warning | process write rate ≥ `process_write_rate_alert_bytes_per_sec` (only when measurement interval > 0) |

---

## 8. Known Limitations

- **No ETW / per-file tracking:** which files are written is not recorded; only disk and process aggregate counters.
- **`GetProcessIoCounters` covers a process's total I/O** (file, device, network), not disk writes exclusively.
- **Polling:** process and telemetry values are snapshots; very short-lived processes between two samples can be missed. Process deltas start with the second monitor sample.
- **`IOCTL_DISK_PERFORMANCE` counts since boot** and resets on reboot; the session total is not the same as a calendar day.
- **SATA SMART requires administrator rights** (`IOCTL_ATA_PASS_THROUGH` with read/write access); without elevation `status = privilege_required`.
- **NVMe SMART** via log page 0x02 is driver-dependent; on some systems `IOCTL_STORAGE_QUERY_PROPERTY` is not available for it (`unsupported` / `error`).
- **USB bridges, RAID controllers and virtual drives** often expose no SMART data or inaccurate telemetry.
- **ATA attributes are vendor-specific:** units of attribute 241 (LBA size), temperature encoding in 194 and the meaning of 231 can vary; the parsers apply conservative plausibility bounds and never invent values.
- **Lifetime write values** exist only where SMART reports them (NVMe Data Units Written or ATA attribute 241).
- **Checksum is reported, not enforced:** with a broken firmware checksum the data remains usable and `checksum_valid` is `false`.
- **No history across runs:** alert history and session values live only in memory of the running `monitor` (max. 200 alert entries); reports are not aggregated persistently.
- **Windows-only:** the implementations use Win32 APIs (`kernel32`, `advapi32`, `ntdll`); the temp root is hard-wired to the workspace path `G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP`.
- **Endless `monitor`** runs until interrupted manually (Ctrl+C); with `--iterations N` it stops after N samples.

---

## 9. References

- Reference project: [ALEX8642/wearwarden](https://github.com/ALEX8642/wearwarden) (MIT license) – inspiration for the wear model, threshold logic and data sources.
- Variant-specific details: [`rust/README.md`](rust/README.md) and [`cpp/README.md`](cpp/README.md).
- German version of this file: [`README.md`](README.md).

