# SMARboM PEI2CSV Converter

*Your unofficial companion app for the NuviaTech Instruments NuMobRAMS device - for cases like a blackout, and so on...*

<img src="SMARboM_PEI2CSV_Converter.png" alt="Bruntálská zubatá žába :-D" width="800"/>

## Overview

`SMARboM PEI2CSV_Converter` is a standalone C++17 CLI utility for Windows (also runnable under Wine on Linux and compilable natively on Linux). It batch-converts binary NuMobRAMS `*.pei` / `*.PEI` measurement files from an `input` folder into comma-separated `*.csv` files in an `output` folder named `<original_name>_<first_epoch>.csv`, leaving input files untouched.


## Download

**Release:** [SMARboM_PEI2CSV_Converter.zip 759 KB](https://github.com/juhele/radioactivity_tools/blob/main/SMARboM_PEI2CSV_Converter/SMARboM_PEI2CSV_Converter.zip) (includes binary files for Windows and GNU/Linux)

SMARboM_PEI2CSV_Converter - GNU/Linux binary

SMARboM_PEI2CSV_Converter.desktop - desktop shortcut for GNU/Linux binary

SMARboM_PEI2CSV_Converter.exe - Windows binary (no shortcut needed, just double click)


## Features

- **Dynamic PEI binary parser**: Reads each file's embedded ASCII `BEGIN ... END` header (up to the `0x1A` separator) to determine channel offsets, types, and scaling constants automatically. Works seamlessly across firmware/schema revisions (e.g., files with or without the `HDOP` column, extra channels, or spectrum arrays).
- **Blackout-resilient recovery**: If a file was truncated mid-record (e.g., due to power loss), all complete records are still extracted and a warning is logged.
- **Batch processing**: Recursively scans the `input` directory for `*.pei` / `*.PEI` files (case-insensitive) and mirrors relative paths into `output`, inserting the first record's `Epoch` timestamp into each CSV filename (`<original_name>_<first_epoch>.csv`, e.g., `20250617_data_002_1750146531.csv`).
- **Live console progress**: Displays an ASCII progress bar, per-file status, record count, timing, and a final batch summary.
- **Append-only timestamped debug log**: Appends detailed per-session and per-file entries (timestamps, file sizes, detected record sizes, record counts, GUID/monitoring metadata, warnings, and errors) to `debug_log.txt`.
- **Zero external dependencies**: Statically linked Windows x86_64 `.exe` requires no extra DLLs or admin rights.

## Output CSV Format

The data output has been optimized to include only essential information and has been minimized as much as possible for transmission over low-bandwidth data links.

Standard comma-separated CSV (`,` delimiter, `.` decimal separator) with the following columns:

| Column | Description | Format / Calculation |
|---|---|---|
| `Epoch` | Unix timestamp (seconds) | Exact integer (`Epoch` channel) |
| `Lat` | Latitude in decimal degrees | `Lat * Const + Offset` (7 decimal places) |
| `Lon` | Longitude in decimal degrees | `Lon * Const + Offset` (7 decimal places) |
| `ader_microsvh` | Average ambient dose equivalent rate (µSv/h) | `Det1_dr_avg / 1000` (4 decimal places) |

Example output:

```csv
Epoch,Lat,Lon,ader_microsvh
1750146531,49.2005708,16.6104801,0.1060
1750146533,49.2005626,16.6104658,0.1060
1750146534,49.2005465,16.6104366,0.1050
```

## DEMO data (Bruntál)

<img src="zubata_zaba.png" alt="Bruntálská zubatá žába :-D" width="96"/>

DEMO data are available – these are real data in the binary *.pei format (from NuviaTech Instruments' NuMobRAMS system), but shifted to a different location and a simulated measurement route (Bruntál, Czech Republic) with a different measurement date – April 1st! :-D (License: Creative Commons Attribution-ShareAlike 4.0 International (CC BY-SA))

**Download:** [DEMO_data_NuMobRAMS_Bruntal.zip 45.2 KB](https://github.com/juhele/radioactivity_tools/blob/main/SMARboM_PEI2CSV_Converter/DEMO_data_NuMobRAMS_Bruntal.zip)

## Usage

1. Place one or more `.pei` / `.PEI` files into the `input` folder next to `SMARboM_PEI2CSV_Converter.exe`.
2. Run `SMARboM_PEI2CSV_Converter.exe` (double-click on Windows, run from Command Prompt/PowerShell, or run via `wine SMARboM_PEI2CSV_Converter.exe` on Linux).
3. Find the converted `.csv` files in the `output` folder and execution logs in `debug_log.txt`.

### Command-Line Options

```text
SMARboM_PEI2CSV_Converter.exe [options]

Options:
  -i, --input <dir>    Input folder with *.pei/*.PEI files (default: input)
  -o, --output <dir>   Output folder for *.csv files       (default: output)
  -l, --log <file>     Debug log file (appended)           (default: debug_log.txt)
      --no-pause       Do not wait for Enter on exit
  -h, --help           Show help message
```

## Building from Source (Linux)

### Windows x86_64 Executable (MinGW-w64 GCC)

```bash
make windows
# or directly:
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic \
  -static -static-libgcc -static-libstdc++ \
  -o SMARboM_PEI2CSV_Converter.exe SMARboM_PEI2CSV_Converter.cpp
```

### Native Linux Binary (Optional)

```bash
make linux
```

### Running the Windows Executable on Linux via Wine

```bash
wine SMARboM_PEI2CSV_Converter.exe --no-pause
```

## Authors & License

Created by **Jan Helebrant** (`czechrad@suro.cz`, [www.suro.cz](https://www.suro.cz)) with **Antigravity** (Google DeepMind).

Released under the MIT No Attribution (MIT-0) License. Copyright 2026 Jan Helebrant.
