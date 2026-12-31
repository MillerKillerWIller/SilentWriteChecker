# SilentWriteChecker (C++)

SSD-/Storage-Wear- und Write-Monitoring-CLI für Windows, eigenständige
Neuimplementierung mit derselben Kern-Funktionalität und demselben CLI-,
Config- und Report-Schema wie die Rust-Variante unter `../rust`.
**Keine externen Bibliotheken**: nur C++20-Standardbibliothek, Win32-API und
Windows SDK (`windows.h`, `winioctl.h`, `ntddscsi.h`, `tlhelp32.h`).

## Warum C++ statt VB.NET

- Direkte Win32-/IOCTL-Anbindung (`DeviceIoControl`, `CreateFileW`,
  `IOCTL_STORAGE_QUERY_PROPERTY`, `IOCTL_ATA_PASS_THROUGH`) ohne P/Invoke-
  Marshalling und ohne Struct-Layout-Umrechnung; die SDK-Header liefern die
  Strukturen (`ATA_PASS_THROUGH_EX`, `DISK_PERFORMANCE`, ...).
- Keine .NET-Runtime-Abhängigkeit, kleine native EXE (ca. 0,5 MB statisch
  gelinkt mit `/MT`), schneller Start.
- C++ war in dieser Umgebung nicht blockiert: MSVC 14.44 + Windows SDK
  10.0.26100.0 sind vorhanden, Build und Tests laufen mit `/W4 /WX`.

## Temp-Regel

Alle Ausgaben, Logs und die Konfiguration liegen ausschließlich unter:

```
G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP
```

Der zentrale Resolver (`src/temp_path.cpp`) ignoriert `%TEMP%`, `%TMP%` und
`%TMPDIR%` absichtlich. `--config`- und `--out-dir`-Pfade außerhalb dieses
Verzeichnisses werden abgelehnt (auch per `..` oder `%TEMP%`). `build.ps1`
setzt `TEMP`/`TMP`/`TMPDIR` für alle Build-Schritte auf dieses Verzeichnis und
legt Objektdateien unter `cpp\build\obj` ab.

## Architektur (`src/`)

| Modul | Aufgabe |
|---|---|
| `main.cpp` | CLI (`scan`, `monitor`, `config`, `temp-path`), Pfad-Guard, Monitor-Loop |
| `temp_path.hpp/.cpp` | Zentraler Temp-Path-Resolver, UTF-8/UTF-16-Wandlung, Pfad-Normalisierung |
| `config.hpp/.cpp` | JSON-Konfiguration, Defaults, strikte Validierung |
| `collector.hpp/.cpp` | Disks, NVMe-/ATA-SMART, Disk-Telemetrie, Volumes, Prozesse, Session-Deltas |
| `wear.hpp/.cpp` | Wear-Modell (600-TB-Referenz, Klassen `fine`/`worth_fixing`/`urgent`, `share_a_year`) |
| `alerts.hpp/.cpp` | Alert-Regeln (SMART, Temperatur, Endurance, Wear-Projektion, Volumen, Prozessrate) |
| `report.hpp/.cpp` | JSON-/Text-Report, Export, Limitations |
| `json.hpp/.cpp` | Eigener JSON-Wert, Pretty-Printer, Parser (für Konfiguration/Tests) |
| `win.hpp/.cpp` | Win32-Wrapper (Handles, IOCTL, Prozesse, Token-Elevation, Systeminfo) |
| `log.hpp/.cpp` | Datei-Logger unter `TEMP\logs\silentwritechecker.log` |
| `util.hpp/.cpp` | UTC-Zeitformatierung, menschenlesbare Größen, Zahlenformatierung |
| `types.hpp` | Gemeinsame Datenstrukturen und Konstanten |

## Build & Tests

Voraussetzungen: MSVC (Visual Studio 2022 Build Tools/Community) und Windows
SDK. `build.ps1` findet beides automatisch (vswhere bzw. Verzeichnisscan).

```powershell
$root = 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
$env:TEMP = "$root\TEMP"; $env:TMP = $env:TEMP; $env:TMPDIR = $env:TEMP
Set-Location "$root\cpp"
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1            # baut build\silentwritechecker.exe
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -RunTests  # baut + führt build\tests.exe aus
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Clean     # entfernt build\
```

Compilerflags: `/nologo /EHsc /std:c++20 /W4 /WX /O2 /utf-8 /DUNICODE /D_UNICODE
/DWIN32_LEAN_AND_MEAN /DNOMINMAX /MT`; Libraries: `kernel32.lib`,
`advapi32.lib`. Es gibt kein CMake-Projekt: `build.ps1` ruft `cl.exe` direkt
mit Response-Dateien (`build\app.rsp`, `build\tests.rsp`) auf, damit Pfade mit
Leerzeichen zuverlässig funktionieren.

## Start

```powershell
$exe = 'G:\KI Projekte\Local Projekt\SilentWriteChecker\cpp\build\silentwritechecker.exe'

& $exe temp-path
& $exe scan                          # vollständiger Textbericht + JSON/Text in TEMP\reports
& $exe scan --format json --quiet    # nur geschriebene Dateipfade auf stdout
& $exe monitor --iterations 5 --interval 2
& $exe monitor                       # bis zum Abbruch (Strg+C)
& $exe config                        # Config anzeigen / Defaults anlegen
& $exe config --reset                # Defaults neu schreiben
& $exe --help
```

Optionen: `--config <pfad>`, `--out-dir <dir>`, `--format json|text|both`,
`--interval <sekunden>` (nur `monitor`, 0.2–3600), `--iterations <n>` (nur
`monitor`, 0 = unendlich), `--quiet`, `--reset` (nur `config`).

### Ausgabedateien

- Default-Konfiguration: `TEMP\config.json` (wird beim ersten Lauf erzeugt)
- Reports: `TEMP\reports\scan-cpp-<YYYYMMDD-HHMMSS>.{json,txt}` + `latest-scan-cpp.{json,txt}`
- Monitor: `TEMP\reports\monitor-cpp.{json,txt}` (wird pro Sample aktualisiert)
- Log: `TEMP\logs\silentwritechecker.log`

## Konfiguration (`TEMP\config.json`)

| Schlüssel | Default | Bedeutung |
|---|---|---|
| `rated_tbw_bytes` | `600000000000000` | Referenz-Endurance (600 TB, 1-TB-SSD-Klasse) |
| `daily_volume_alert_bytes` | `50000000000` | Session-Schreibvolumen für `SESSION_WRITE_VOLUME_HIGH` |
| `process_write_rate_alert_bytes_per_sec` | `50000000` | Prozess-Schreibrate für `PROCESS_WRITE_RATE_HIGH` |
| `temp_warn_c` / `temp_crit_c` | `70` / `80` | Temperaturschwellen |
| `endurance_warn_percent` / `endurance_crit_percent` | `80` / `95` | Endurance-Schwellen |
| `monitor_interval_secs` | `2` | Monitor-Intervall (0.2–3600) |
| `max_processes` | `15` | Anzahl gelisteter Top-Prozesse (1–1000) |
| `report_format` | `"both"` | `json`, `text` oder `both` |
| `log_level` | `"info"` | `debug`, `info`, `warn`, `error` |

Unbekannte Schlüssel und ungültige Werte führen zu einem Fehler mit Exit-Code 1.

## Datenquellen & Fehlerpfade

- **Disk-Identität**: `IOCTL_STORAGE_QUERY_PROPERTY` (`StorageDeviceProperty`), Seek-Penalty-Property für SSD-Erkennung, `IOCTL_DISK_GET_DRIVE_GEOMETRY_EX` für Größe.
- **NVMe-SMART**: Log Page `0x02` via `IOCTL_STORAGE_QUERY_PROPERTY` (`StorageDeviceProtocolSpecificProperty`), funktioniert ohne Admin. Status `unsupported` bei nicht unterstützten Laufwerken.
- **SATA-SMART**: `IOCTL_ATA_PASS_THROUGH` (SMART READ DATA). Benötigt Admin-Rechte; ohne Elevation Status `privilege_required` mit `ERROR_ACCESS_DENIED (5)`. Parser ist mit synthetischen Logs getestet.
- **Telemetrie**: `IOCTL_DISK_PERFORMANCE` (kumulative Lese-/Schreibbytes seit Boot, non-admin); Raten entstehen aus Delta zwischen Samples.
- **Volumes**: `GetLogicalDrives`, `GetDiskFreeSpaceExW`, `IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS`.
- **Prozesse**: Toolhelp32-Snapshot + `GetProcessIoCounters` + `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION)`; geschützte Prozesse werden gezählt (`processes_inaccessible`), nicht geschätzt.
- **Wear**: `scan` nutzt den Lebenszeit-Durchschnitt (Lifetime-Writes / Power-On-Hours); `monitor` ab Sample 2 die beobachtete Session-Rate. HDDs: `not_applicable`.

## Tests

`tests/tests.cpp` ist ein eigener, assert-basierter Testrunner (kein Framework):
JSON-Parser/Printer, Pfad-Guard, Config, Wear-Referenzklassen (16/17/164/165 GB
pro Tag), Alert-Regeln, synthetische NVMe-/ATA-SMART-Logs, Fehler-Mapping sowie
ein echter Scan mit Report-Export in ein temporäres Unterverzeichnis von
`TEMP` (wird danach aufgeräumt).

## Hinweise / Grenzen

- Prozess-Counter umfassen alle I/O-Typen (Datei, Gerät, Netzwerk), nicht nur Disk-Writes.
- Kein ETW/Per-File-Tracking; Polling verpasst sehr kurzlebige Prozesse.
- Telemetrie zählt seit Boot und wird bei Reboot zurückgesetzt.
- RAID/USB/Virtuelle Controller liefern ggf. keine SMART-Daten.
- Als Inspiration aus WearWarden übernommen: Wear-Klassen/Formel, `share_a_year`-Darstellung, NVMe-Health-Log-Parsing, Top-Writer-/Volumen-Alarm-Idee, Privacy-Grundsatz. Eigenständig: CLI, Win32-Direktanbindung, Telemetrie-/Prozess-Polling, Alert-Engine, Reports.
