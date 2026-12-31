# SilentWriteChecker (Rust)

SSD-/Storage-Wear- und Write-Monitoring-CLI für Windows, inspiriert von
[WearWarden](https://github.com/ALEX8642/wearwarden), aber eigenständig als
CLI mit Fokus auf Storage-SMART, Disk-Telemetrie und Prozess-Schreiblast
implementiert. **Keine externen Crates** (nur `std` + handgeschriebene Win32-FFI).

## Temp-Regel

Alle Ausgaben, Logs und die Konfiguration liegen ausschließlich unter:

```
G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP
```

Der zentrale Resolver (`src/temp_path.rs`) ignoriert `%TEMP%`, `%TMP%` und
`%TMPDIR%` absichtlich. `--config`- und `--out-dir`-Pfade außerhalb dieses
Verzeichnisses werden abgelehnt (auch per `..` oder `%TEMP%`).

## Architektur (`src/`)

| Modul | Aufgabe |
|---|---|
| `main.rs` | CLI (`scan`, `monitor`, `config`, `temp-path`), Pfad-Guard, Monitor-Loop |
| `temp_path.rs` | Zentraler Temp-Path-Resolver (Literalpfad, Tests) |
| `config.rs` | JSON-Konfiguration, Defaults, strikte Validierung |
| `collector.rs` | Disks, NVMe-/ATA-SMART, Disk-Telemetrie, Volumes, Prozesse, Session-Deltas |
| `wear.rs` | Wear-Modell (600-TB-Referenz, Klassen `fine`/`worth_fixing`/`urgent`, `share_a_year`) |
| `alerts.rs` | Alert-Regeln (SMART, Temperatur, Endurance, Wear-Projektion, Volumen, Prozessrate) |
| `report.rs` | JSON-/Text-Report, Export, Limitations |
| `json.rs` | Eigener JSON-Wert, Pretty-Printer, Parser (für Konfiguration/Tests) |
| `sys.rs` | Win32-FFI (kernel32, advapi32, ntdll) |
| `log.rs` | Datei-Logger unter `TEMP\logs\silentwritechecker.log` |
| `util.rs` | UTC-Zeitformatierung, menschenlesbare Größen |

## Build & Tests

```powershell
$root = 'G:\KI Projekte\Local Projekt\SilentWriteChecker'
$env:TEMP = "$root\TEMP"; $env:TMP = $env:TEMP; $env:TMPDIR = $env:TEMP
$env:CARGO_TARGET_DIR = "$root\TEMP\cargo-target"
$env:RUSTFLAGS = '-D warnings'
Set-Location "$root\rust"
cargo build --release --offline
cargo test --offline
```

Optionale Warnungen aktiv (statt Abbruch): `$env:RUSTFLAGS = '-W warnings'`.

## Start

```powershell
$exe = "$root\TEMP\cargo-target\release\silentwritechecker.exe"   # oder rust\bin\silentwritechecker.exe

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
- Reports: `TEMP\reports\scan-rust-<YYYYMMDD-HHMMSS>.{json,txt}` + `latest-scan-rust.{json,txt}`
- Monitor: `TEMP\reports\monitor-rust.{json,txt}` (wird pro Sample aktualisiert)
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

## Hinweise / Grenzen

- Prozess-Counter umfassen alle I/O-Typen (Datei, Gerät, Netzwerk), nicht nur Disk-Writes.
- Kein ETW/Per-File-Tracking; Polling verpasst sehr kurzlebige Prozesse.
- Telemetrie zählt seit Boot und wird bei Reboot zurückgesetzt.
- RAID/USB/Virtuelle Controller liefern ggf. keine SMART-Daten.
- Als Inspiration aus WearWarden übernommen: Wear-Klassen/Formel, `share_a_year`-Darstellung, NVMe-Health-Log-Parsing, Top-Writer-/Volumen-Alarm-Idee, Privacy-Grundsatz. Eigenständig: CLI, Win32-Direktanbindung, Telemetrie-/Prozess-Polling, Alert-Engine, Reports.
