// ============================================================================
// SMARboM PEI2CSV_Converter
// Your unofficial companion app for the NuviaTech Instruments NuMobRAMS device
// - for cases like a blackout, and so on...
//
// Batch-converts binary NuMobRAMS *.pei / *.PEI files from the "input" folder
// into comma-separated *.csv files in the "output" folder named:
//   <original_name>_<first_epoch>.csv
// containing:
//   Epoch, Lat, Lon, ader_microsvh (computed as Det1_dr_avg / 1000.0)
//
// Features:
//   - Dynamic PEI binary header parsing (supports schema variations such as
//     optional HDOP columns, future channels, or spectrum arrays)
//   - Blackout-resilient parsing (recovers all complete records even if the
//     final record was truncated mid-write)
//   - Live console progress indicator and summary
//   - Timestamped append-only debug log ("debug_log.txt")
//   - Cross-compilable on Linux with MinGW-w64 GCC for Windows x86_64
//     (zero external DLL dependencies; runs natively on Windows and under Wine)
//
// Authors: Jan Helebrant (www.suro.cz) & Antigravity (Google DeepMind)
// Created with Antigravity AI, released under MIT No Attribution (MIT-0) License
// Copyright 2026 Jan Helebrant, czechrad@suro.cz, www.suro.cz
// ============================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr const char* APP_NAME = "SMARboM PEI2CSV_Converter";
constexpr const char* APP_VERSION = "1.0.0";
constexpr const char* APP_SUBTITLE =
    "Your unofficial companion app for the NuviaTech Instruments NuMobRAMS device\n"
    "  - for cases like a blackout, and so on...";

// Supported PEI binary data types as documented in PEI file headers
enum class PeiDataType {
    Ascii,    // as: 1 byte per element (ASCII characters)
    Byte,     // by: 1 byte unsigned (0..255)
    Double,   // db: 8 byte IEEE-754 double
    Float,    // fl: 4 byte IEEE-754 float
    Int16,    // in: 2 byte signed integer (-32768..32767)
    Int32,    // li: 4 byte signed longint (-2147483648..2147483647)
    Int8,     // si: 1 byte signed shortint (-128..127)
    UInt16    // wd: 2 byte unsigned word (0..65535)
};

struct PeiField {
    std::string name;
    size_t arrayLen = 1;
    PeiDataType type = PeiDataType::Byte;
    bool isSpectrum = false;
    double constVal = 1.0;
    double offsetVal = 0.0;
    std::string unit;
    std::string comment;
    size_t byteOffset = 0;
    size_t elemSize = 1;
};

struct PeiSchema {
    std::string guid;
    std::string monitoring;
    std::vector<PeiField> fields;
    std::unordered_map<std::string, size_t> fieldIndex;
    size_t recordSize = 0;
    size_t dataStartOffset = 0;
};

struct ConversionResult {
    bool success = false;
    fs::path outputPath;
    bool hasFirstEpoch = false;
    int64_t firstEpoch = 0;
    size_t fileSizeBytes = 0;
    size_t recordSizeBytes = 0;
    size_t recordsWritten = 0;
    size_t trailingBytes = 0;
    std::string guid;
    std::string monitoring;
    std::string warningMessage;
    std::string errorMessage;
    double elapsedMs = 0.0;
};

struct AppConfig {
    fs::path inputDir = "input";
    fs::path outputDir = "output";
    fs::path logFile = "debug_log.txt";
    bool noPause = false;
    bool showHelp = false;
};

// Trim leading and trailing whitespace (including '\r')
std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

// Current local timestamp formatted as YYYY-MM-DD HH:MM:SS
std::string getTimestamp() {
    auto now = std::chrono::system_clock::now();
    std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
    std::tm localTm{};
#ifdef _WIN32
    localtime_s(&localTm, &nowTime);
#else
    localtime_r(&nowTime, &localTm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&localTm, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

// Split a CSV line by ',' preserving empty fields
std::vector<std::string> splitByComma(const std::string& line) {
    std::vector<std::string> parts;
    std::string current;
    for (char c : line) {
        if (c == ',') {
            parts.push_back(trim(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    parts.push_back(trim(current));
    return parts;
}

bool parsePeiDataType(const std::string& rawType, PeiDataType& outType, size_t& outSize, bool& outIsSpectrum) {
    std::string t = trim(rawType);
    outIsSpectrum = false;
    if (!t.empty() && t.back() == '*') {
        outIsSpectrum = true;
        t.pop_back();
    }
    t = toLowerAscii(t);

    if (t == "as") { outType = PeiDataType::Ascii;  outSize = 1; return true; }
    if (t == "by") { outType = PeiDataType::Byte;   outSize = 1; return true; }
    if (t == "db") { outType = PeiDataType::Double; outSize = 8; return true; }
    if (t == "fl") { outType = PeiDataType::Float;  outSize = 4; return true; }
    if (t == "in") { outType = PeiDataType::Int16;  outSize = 2; return true; }
    if (t == "li") { outType = PeiDataType::Int32;  outSize = 4; return true; }
    if (t == "si") { outType = PeiDataType::Int8;   outSize = 1; return true; }
    if (t == "wd") { outType = PeiDataType::UInt16; outSize = 2; return true; }
    return false;
}

// Safe little-endian readers (PEI binary files are little-endian)
inline uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline int16_t readI16LE(const uint8_t* p) {
    return static_cast<int16_t>(readU16LE(p));
}

inline uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline int32_t readI32LE(const uint8_t* p) {
    return static_cast<int32_t>(readU32LE(p));
}

inline float readF32LE(const uint8_t* p) {
    uint32_t bits = readU32LE(p);
    float val = 0.0f;
    std::memcpy(&val, &bits, sizeof(val));
    return val;
}

inline double readF64LE(const uint8_t* p) {
    uint64_t lo = static_cast<uint64_t>(readU32LE(p));
    uint64_t hi = static_cast<uint64_t>(readU32LE(p + 4));
    uint64_t bits = lo | (hi << 32);
    double val = 0.0;
    std::memcpy(&val, &bits, sizeof(val));
    return val;
}

// Read a scalar numeric field from a binary record and apply PEI Const/Offset rules:
// - For 'fl' and 'db': Const is decimal display digits (not a multiplier), so value = raw + offset.
// - For integer types: value = raw * const + offset.
double readScaledNumericField(const uint8_t* recordPtr, const PeiField& field) {
    const uint8_t* p = recordPtr + field.byteOffset;
    switch (field.type) {
        case PeiDataType::Byte:
            return static_cast<double>(*p) * field.constVal + field.offsetVal;
        case PeiDataType::Int8:
            return static_cast<double>(static_cast<int8_t>(*p)) * field.constVal + field.offsetVal;
        case PeiDataType::Int16:
            return static_cast<double>(readI16LE(p)) * field.constVal + field.offsetVal;
        case PeiDataType::UInt16:
            return static_cast<double>(readU16LE(p)) * field.constVal + field.offsetVal;
        case PeiDataType::Int32:
            return static_cast<double>(readI32LE(p)) * field.constVal + field.offsetVal;
        case PeiDataType::Float:
            return static_cast<double>(readF32LE(p)) + field.offsetVal;
        case PeiDataType::Double:
            return readF64LE(p) + field.offsetVal;
        case PeiDataType::Ascii:
        default:
            return 0.0;
    }
}

// Read Epoch as exact 64-bit integer when stored as an unscaled integer field
int64_t readEpochField(const uint8_t* recordPtr, const PeiField& field) {
    const uint8_t* p = recordPtr + field.byteOffset;
    if (field.constVal == 1.0 && field.offsetVal == 0.0) {
        switch (field.type) {
            case PeiDataType::Int32:  return static_cast<int64_t>(readI32LE(p));
            case PeiDataType::Int16:  return static_cast<int64_t>(readI16LE(p));
            case PeiDataType::UInt16: return static_cast<int64_t>(readU16LE(p));
            case PeiDataType::Byte:   return static_cast<int64_t>(*p);
            case PeiDataType::Int8:   return static_cast<int64_t>(static_cast<int8_t>(*p));
            default: break;
        }
    }
    return static_cast<int64_t>(std::llround(readScaledNumericField(recordPtr, field)));
}

// Parse the ASCII PEI header preceding the 0x1A (SUB/EOF) separator byte
bool parsePeiHeader(const std::vector<uint8_t>& fileData, PeiSchema& schema, std::string& errorMsg) {
    auto it1a = std::find(fileData.begin(), fileData.end(), static_cast<uint8_t>(0x1A));
    if (it1a == fileData.end()) {
        errorMsg = "Header terminator byte (0x1A) not found; not a valid PEI file.";
        return false;
    }

    size_t headerLen = static_cast<size_t>(it1a - fileData.begin());
    schema.dataStartOffset = headerLen + 1;

    std::string headerText(reinterpret_cast<const char*>(fileData.data()), headerLen);
    std::istringstream iss(headerText);
    std::string rawLine;

    bool inBeginBlock = false;
    bool foundBegin = false;
    bool foundEnd = false;
    size_t currentOffset = 0;

    while (std::getline(iss, rawLine)) {
        std::string line = trim(rawLine);
        if (line.empty()) continue;

        if (!inBeginBlock) {
            if (line == "BEGIN") {
                inBeginBlock = true;
                foundBegin = true;
                continue;
            }
            if (line.rfind("GUID=", 0) == 0) {
                schema.guid = trim(line.substr(5));
            } else if (line.rfind("MONITORING=", 0) == 0) {
                schema.monitoring = trim(line.substr(11));
            }
            continue;
        }

        if (line == "END") {
            inBeginBlock = false;
            foundEnd = true;
            break;
        }

        // Format: Name, Array, Data_type, Const, Offset, Unit, Comment
        std::vector<std::string> parts = splitByComma(line);
        if (parts.size() < 5) {
            errorMsg = "Malformed channel definition in PEI header: '" + line + "'";
            return false;
        }

        PeiField field;
        field.name = parts[0];

        try {
            long long arrVal = std::stoll(parts[1]);
            if (arrVal <= 0) {
                errorMsg = "Invalid array length for channel '" + field.name + "': " + parts[1];
                return false;
            }
            field.arrayLen = static_cast<size_t>(arrVal);
        } catch (...) {
            errorMsg = "Cannot parse array length for channel '" + field.name + "': " + parts[1];
            return false;
        }

        if (!parsePeiDataType(parts[2], field.type, field.elemSize, field.isSpectrum)) {
            errorMsg = "Unsupported PEI data type '" + parts[2] + "' for channel '" + field.name + "'";
            return false;
        }

        if (field.type != PeiDataType::Ascii) {
            try {
                field.constVal = parts[3].empty() ? 1.0 : std::stod(parts[3]);
                field.offsetVal = parts[4].empty() ? 0.0 : std::stod(parts[4]);
            } catch (...) {
                errorMsg = "Cannot parse Const/Offset for channel '" + field.name + "'";
                return false;
            }
        }

        if (parts.size() >= 6) field.unit = parts[5];
        if (parts.size() >= 7) field.comment = parts[6];

        field.byteOffset = currentOffset;
        currentOffset += field.arrayLen * field.elemSize;

        schema.fieldIndex[field.name] = schema.fields.size();
        schema.fields.push_back(std::move(field));
    }

    if (!foundBegin || !foundEnd) {
        errorMsg = "Incomplete PEI header: missing BEGIN or END marker.";
        return false;
    }

    if (schema.fields.empty() || currentOffset == 0) {
        errorMsg = "PEI header defines zero data channels.";
        return false;
    }

    schema.recordSize = currentOffset;
    return true;
}

// Helper to render a compact ASCII progress bar
std::string makeProgressBar(size_t current, size_t total, size_t width = 24) {
    double ratio = (total > 0) ? static_cast<double>(current) / static_cast<double>(total) : 1.0;
    if (ratio < 0.0) ratio = 0.0;
    if (ratio > 1.0) ratio = 1.0;
    size_t filled = static_cast<size_t>(std::round(ratio * static_cast<double>(width)));
    std::string bar;
    bar.reserve(width + 2);
    bar.push_back('[');
    for (size_t i = 0; i < width; ++i) {
        bar.push_back(i < filled ? '#' : '-');
    }
    bar.push_back(']');
    return bar;
}

// Convert a single PEI file to CSV.
// baseOutputPath is the target path without the _<first_epoch> suffix (e.g. output/foo.csv);
// when at least one record is present, the first Epoch value is inserted before ".csv":
//   output/foo_<first_epoch>.csv
ConversionResult convertPeiFile(const fs::path& inputPath, const fs::path& baseOutputPath) {
    ConversionResult res;
    auto startTime = std::chrono::steady_clock::now();

    // Read full binary file into memory
    std::ifstream inFile(inputPath, std::ios::binary | std::ios::ate);
    if (!inFile.is_open()) {
        res.errorMessage = "Failed to open input file for reading.";
        return res;
    }

    std::streamsize fsize = inFile.tellg();
    if (fsize < 0) {
        res.errorMessage = "Failed to determine input file size.";
        return res;
    }
    res.fileSizeBytes = static_cast<size_t>(fsize);
    inFile.seekg(0, std::ios::beg);

    std::vector<uint8_t> buffer(res.fileSizeBytes);
    if (res.fileSizeBytes > 0) {
        if (!inFile.read(reinterpret_cast<char*>(buffer.data()), fsize)) {
            res.errorMessage = "Failed to read binary contents of input file.";
            return res;
        }
    }
    inFile.close();

    // Parse PEI header
    PeiSchema schema;
    if (!parsePeiHeader(buffer, schema, res.errorMessage)) {
        return res;
    }

    res.recordSizeBytes = schema.recordSize;
    res.guid = schema.guid;
    res.monitoring = schema.monitoring;

    // Locate required fields
    const char* requiredFields[] = {"Epoch", "Lat", "Lon", "Det1_dr_avg"};
    for (const char* req : requiredFields) {
        if (schema.fieldIndex.find(req) == schema.fieldIndex.end()) {
            res.errorMessage = std::string("Missing required PEI channel: '") + req + "'";
            return res;
        }
    }

    const PeiField& epochField = schema.fields[schema.fieldIndex["Epoch"]];
    const PeiField& latField = schema.fields[schema.fieldIndex["Lat"]];
    const PeiField& lonField = schema.fields[schema.fieldIndex["Lon"]];
    const PeiField& drAvgField = schema.fields[schema.fieldIndex["Det1_dr_avg"]];

    size_t bodyBytes = buffer.size() - schema.dataStartOffset;
    size_t totalRecords = bodyBytes / schema.recordSize;
    res.trailingBytes = bodyBytes % schema.recordSize;

    const uint8_t* dataPtr = buffer.data() + schema.dataStartOffset;

    // Build final output filename by inserting _<first_epoch> before .csv when records exist
    fs::path finalOutputPath = baseOutputPath;
    if (totalRecords > 0) {
        res.firstEpoch = readEpochField(dataPtr, epochField);
        res.hasFirstEpoch = true;
        std::string newFileName =
            baseOutputPath.stem().string() + "_" + std::to_string(res.firstEpoch) + ".csv";
        finalOutputPath = baseOutputPath.parent_path() / newFileName;
    }
    res.outputPath = finalOutputPath;

    if (res.trailingBytes != 0) {
        std::ostringstream woss;
        woss << "Detected " << res.trailingBytes
             << " trailing incomplete bytes at EOF (possible power-loss/blackout truncation); "
             << "recovered " << totalRecords << " complete records.";
        res.warningMessage = woss.str();
    } else if (totalRecords == 0) {
        res.warningMessage = "PEI file contains valid header but 0 data records.";
    }

    // Ensure parent output directory exists
    try {
        if (finalOutputPath.has_parent_path()) {
            fs::create_directories(finalOutputPath.parent_path());
        }
    } catch (const fs::filesystem_error& e) {
        res.errorMessage = std::string("Failed to create output directory: ") + e.what();
        return res;
    }

    // Open output CSV file with large write buffer for fast batch processing
    std::ofstream outFile(finalOutputPath, std::ios::out | std::ios::trunc);
    if (!outFile.is_open()) {
        res.errorMessage = "Failed to open output CSV file for writing.";
        return res;
    }

    // Write CSV header
    outFile << "Epoch,Lat,Lon,ader_microsvh\n";

    // Stream formatted CSV rows
    std::ostringstream chunk;
    chunk.imbue(std::locale::classic());
    constexpr size_t FLUSH_EVERY = 2048;

    for (size_t i = 0; i < totalRecords; ++i) {
        const uint8_t* recPtr = dataPtr + (i * schema.recordSize);

        int64_t epoch = readEpochField(recPtr, epochField);
        double lat = readScaledNumericField(recPtr, latField);
        double lon = readScaledNumericField(recPtr, lonField);
        double det1DrAvg = readScaledNumericField(recPtr, drAvgField);
        double aderMicroSvh = det1DrAvg / 1000.0;

        chunk << epoch << ','
              << std::fixed << std::setprecision(7) << lat << ','
              << std::fixed << std::setprecision(7) << lon << ','
              << std::fixed << std::setprecision(4) << aderMicroSvh << '\n';

        if ((i + 1) % FLUSH_EVERY == 0) {
            outFile << chunk.str();
            chunk.str("");
            chunk.clear();
        }
    }

    if (!chunk.str().empty()) {
        outFile << chunk.str();
    }

    outFile.flush();
    if (!outFile.good()) {
        res.errorMessage = "I/O write error occurred while saving CSV output.";
        outFile.close();
        return res;
    }
    outFile.close();

    auto endTime = std::chrono::steady_clock::now();
    res.elapsedMs = std::chrono::duration<double, std::milli>(endTime - startTime).count();
    res.recordsWritten = totalRecords;
    res.success = true;
    return res;
}

bool isInteractiveStdin() {
#ifdef _WIN32
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

void printBanner() {
    std::cout << "========================================================================\n"
              << "  " << APP_NAME << "  v" << APP_VERSION << "\n"
              << "  " << APP_SUBTITLE << "\n"
              << "========================================================================\n\n";
}

void printHelp(const char* exeName) {
    printBanner();
    std::cout << "Usage:\n"
              << "  " << exeName << " [options]\n\n"
              << "Options:\n"
              << "  -i, --input <dir>    Input folder with *.pei/*.PEI files (default: input)\n"
              << "  -o, --output <dir>   Output folder for *.csv files       (default: output)\n"
              << "  -l, --log <file>     Debug log file (appended)           (default: debug_log.txt)\n"
              << "      --no-pause       Do not wait for Enter on exit\n"
              << "  -h, --help           Show this help message\n\n"
              << "CSV Output Columns:\n"
              << "  Epoch,Lat,Lon,ader_microsvh\n"
              << "  where ader_microsvh = Det1_dr_avg / 1000\n";
}

bool parseArgs(int argc, char* argv[], AppConfig& cfg, std::string& err) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            cfg.showHelp = true;
            return true;
        } else if (arg == "--no-pause") {
            cfg.noPause = true;
        } else if ((arg == "-i" || arg == "--input") && i + 1 < argc) {
            cfg.inputDir = argv[++i];
        } else if ((arg == "-o" || arg == "--output") && i + 1 < argc) {
            cfg.outputDir = argv[++i];
        } else if ((arg == "-l" || arg == "--log") && i + 1 < argc) {
            cfg.logFile = argv[++i];
        } else {
            err = "Unknown or incomplete argument: " + arg;
            return false;
        }
    }
    return true;
}

class DebugLogger {
public:
    explicit DebugLogger(const fs::path& path) : path_(path) {
        file_.open(path_, std::ios::out | std::ios::app);
    }

    bool isOpen() const { return file_.is_open(); }

    void writeLine(const std::string& level, const std::string& message) {
        if (!file_.is_open()) return;
        file_ << "[" << getTimestamp() << "] [" << level << "] " << message << "\n";
        file_.flush();
    }

    void writeRaw(const std::string& line) {
        if (!file_.is_open()) return;
        file_ << line << "\n";
        file_.flush();
    }

private:
    fs::path path_;
    std::ofstream file_;
};

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // Enable UTF-8 output in Windows console
    SetConsoleOutputCP(CP_UTF8);
#endif

    AppConfig cfg;
    std::string argErr;
    if (!parseArgs(argc, argv, cfg, argErr)) {
        std::cerr << "Error: " << argErr << "\nUse --help for usage information.\n";
        return 1;
    }

    if (cfg.showHelp) {
        printHelp(argc > 0 ? argv[0] : "SMARboM_PEI2CSV_Converter");
        return 0;
    }

    printBanner();

    auto sessionStart = std::chrono::steady_clock::now();

    // Ensure debug log parent directory exists if a nested log path was specified
    if (cfg.logFile.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(cfg.logFile.parent_path(), ec);
    }

    // Open append-only debug log
    DebugLogger logger(cfg.logFile);
    if (!logger.isOpen()) {
        std::cerr << "Warning: Could not open debug log file '" << cfg.logFile.string()
                  << "' for appending.\n";
    }

    logger.writeRaw("========================================================================");
    logger.writeLine("INFO", std::string(APP_NAME) + " v" + APP_VERSION + " session started");
    logger.writeLine("INFO", "Input directory : " + fs::absolute(cfg.inputDir).string());
    logger.writeLine("INFO", "Output directory: " + fs::absolute(cfg.outputDir).string());

    // Ensure input and output directories exist
    try {
        fs::create_directories(cfg.inputDir);
        fs::create_directories(cfg.outputDir);
    } catch (const fs::filesystem_error& e) {
        std::string msg = std::string("Error creating directories: ") + e.what();
        std::cerr << msg << "\n";
        logger.writeLine("ERROR", msg);
        return 1;
    }

    std::cout << "Input folder : " << cfg.inputDir.string() << "\n"
              << "Output folder: " << cfg.outputDir.string() << "\n"
              << "Debug log    : " << cfg.logFile.string() << "\n\n";

    // Scan input directory recursively for *.pei / *.PEI files
    std::vector<fs::path> peiFiles;
    try {
        for (const auto& entry : fs::recursive_directory_iterator(cfg.inputDir)) {
            if (entry.is_regular_file()) {
                std::string ext = toLowerAscii(entry.path().extension().string());
                if (ext == ".pei") {
                    peiFiles.push_back(entry.path());
                }
            }
        }
    } catch (const fs::filesystem_error& e) {
        std::string msg = std::string("Error scanning input directory: ") + e.what();
        std::cerr << msg << "\n";
        logger.writeLine("ERROR", msg);
        return 1;
    }

    std::sort(peiFiles.begin(), peiFiles.end());

    if (peiFiles.empty()) {
        std::string msg = "No *.pei / *.PEI files found in '" + cfg.inputDir.string() + "'.";
        std::cout << msg << "\n"
                  << "Place NuMobRAMS .pei files into the '" << cfg.inputDir.string()
                  << "' folder and run the converter again.\n";
        logger.writeLine("WARN", msg);
        logger.writeLine("INFO", "Session finished (0 files processed).");

        if (!cfg.noPause && isInteractiveStdin()) {
            std::cout << "\nPress Enter to close...";
            std::cin.get();
        }
        return 0;
    }

    std::cout << "Found " << peiFiles.size() << " PEI file(s). Starting batch conversion...\n\n";
    logger.writeLine("INFO", "Discovered " + std::to_string(peiFiles.size()) + " PEI file(s).");

    size_t succeeded = 0;
    size_t failed = 0;
    size_t warnings = 0;
    size_t totalRecords = 0;

    for (size_t idx = 0; idx < peiFiles.size(); ++idx) {
        const fs::path& inPath = peiFiles[idx];
        fs::path relPath = fs::relative(inPath, cfg.inputDir);
        fs::path outPath = cfg.outputDir / relPath;
        outPath.replace_extension(".csv");

        double pct = (static_cast<double>(idx + 1) * 100.0) / static_cast<double>(peiFiles.size());

        std::cout << makeProgressBar(idx + 1, peiFiles.size()) << " "
                  << std::setw(3) << (idx + 1) << "/" << peiFiles.size()
                  << " (" << std::fixed << std::setprecision(1) << std::setw(5) << pct << "%) "
                  << relPath.string() << " ... " << std::flush;

        ConversionResult res = convertPeiFile(inPath, outPath);

        if (res.success) {
            ++succeeded;
            totalRecords += res.recordsWritten;

            std::cout << "OK -> " << res.outputPath.filename().string()
                      << " (" << res.recordsWritten << " records, "
                      << std::fixed << std::setprecision(1) << res.elapsedMs << " ms)";
            if (!res.warningMessage.empty()) {
                ++warnings;
                std::cout << " [WARN]";
            }
            std::cout << "\n";

            std::ostringstream logOss;
            logOss << "OK | File: " << relPath.string()
                   << " -> " << res.outputPath.filename().string()
                   << " | Size: " << res.fileSizeBytes << " B"
                   << " | RecordSize: " << res.recordSizeBytes << " B"
                   << " | Records: " << res.recordsWritten
                   << " | Time: " << std::fixed << std::setprecision(2) << res.elapsedMs << " ms";
            if (!res.guid.empty()) {
                logOss << " | GUID: " << res.guid;
            }
            if (!res.monitoring.empty()) {
                logOss << " | Mode: " << res.monitoring;
            }
            logger.writeLine("INFO", logOss.str());

            if (!res.warningMessage.empty()) {
                std::cout << "    Warning: " << res.warningMessage << "\n";
                logger.writeLine("WARN", relPath.string() + ": " + res.warningMessage);
            }
        } else {
            ++failed;
            std::cout << "FAILED (" << res.errorMessage << ")\n";
            logger.writeLine("ERROR", "FAILED | File: " + relPath.string() + " | Reason: " + res.errorMessage);
        }
    }

    auto sessionEnd = std::chrono::steady_clock::now();
    double totalElapsedSec = std::chrono::duration<double>(sessionEnd - sessionStart).count();

    std::ostringstream summaryOss;
    summaryOss << "Batch finished | Files: " << peiFiles.size()
               << " | Succeeded: " << succeeded
               << " | Failed: " << failed
               << " | Warnings: " << warnings
               << " | Total records: " << totalRecords
               << " | Elapsed: " << std::fixed << std::setprecision(3) << totalElapsedSec << " s";

    logger.writeLine("INFO", summaryOss.str());

    std::cout << "\n========================================================================\n"
              << "  Conversion Summary\n"
              << "========================================================================\n"
              << "  Files processed : " << peiFiles.size() << "\n"
              << "  Succeeded       : " << succeeded << "\n"
              << "  Failed          : " << failed << "\n"
              << "  Warnings        : " << warnings << "\n"
              << "  Total records   : " << totalRecords << "\n"
              << "  Elapsed time    : " << std::fixed << std::setprecision(3) << totalElapsedSec << " s\n"
              << "  Output folder   : " << cfg.outputDir.string() << "\n"
              << "  Debug log       : " << cfg.logFile.string() << "\n"
              << "========================================================================\n";

    if (!cfg.noPause && isInteractiveStdin()) {
        std::cout << "\nPress Enter to close...";
        std::cin.get();
    }

    return (failed == 0) ? 0 : 2;
}

// ============================================================================
// Created by Jan Helebrant with Antigravity (Google DeepMind)
// Released under the MIT No Attribution (MIT-0) License
// Copyright 2026 Jan Helebrant, czechrad@suro.cz, www.suro.cz
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
// ============================================================================
