### Added
- M5Stack Cardputer-Adv support (ESP32-S3, 8 MB flash, no PSRAM). The EchoLink station list is kept in a file, on the microSD card if one is in or in flash otherwise, rather than in RAM. **Install it once over USB**; later releases can then be installed over the air.
- Cardputer-Adv: `-` and `=` (+) change the volume.
- The letter lists and search, on the device and in the web config, now show every station online in the directory after your saved servers, a page at a time. Favoriting a station from the directory adds it to your saved servers.
- The home screen shows a progress bar while the station list downloads.

### Changed
- Backups (download, and export to the SD card) hold your settings plus only your favorite and hand-added servers, not the whole list. Restoring merges those into the current list instead of replacing it. Older full server-list files still import as before.
- The web config loads the server list one page at a time.

### Fixed
- Cardputer-Adv: exporting a backup to the SD card could fail with an error saying the card couldn't be written (it ran out of memory).
- Cardputer-Adv: the device could crash or run out of memory while the web config was open.
