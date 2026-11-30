### New
- Crash reports (T-Deck Plus, Tab5, T-Display-P4, Wio Tracker L2). If the device restarts after a crash, it now says so on screen, and saves a report to the microSD card's `crash` folder. The web config's new Crash reports section lists the reports and downloads them. If something goes wrong, please send us these files.

### Changed
- bmorcelli's Launcher: install the full image (`scheff-echolink-<board>-vX.Y.Z.bin`), not the `-app.bin`. Only the full image makes Launcher create the storage space for the server list, so favorites and edits are kept even without a microSD card.
