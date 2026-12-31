# SilentWriteChecker
SilentWriteChecker (Rust &amp; C++) überwacht SSD-Abnutzung, Schreiblast und I/O unter Windows – inspiriert von WearWarden. Es liest NVMe-SMART, SATA-SMART (inkl. Checksum-Prüfung), Disk-Telemetrie und Prozess-I/O, berechnet Wear-Klassen sowie Alerts, exportiert JSON/Text-Reports und hält alle Temp-/Log-Dateien strikt im eigenen TEMP-Ordner.
