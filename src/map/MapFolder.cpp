#include "eng/map/MapFolder.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace eng::map {

namespace {

constexpr int kFormat = 1;
constexpr size_t kMaxFileBytes = 1 << 20;  // a full chunk is about 10 KB
constexpr size_t kMaxErrors = 20;
constexpr const char* kInfoName = "map.txt";

uint64_t textHash(std::string_view s) {
    uint64_t h = 14695981039346656037ull;
    for (char c : s)
        if (c != '\r') h = (h ^ uint8_t(c)) * 1099511628211ull;
    return h;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// ── Writing ─────────────────────────────────────────────────────────────────

void addNumber(std::string& out, int v) {
    char buf[16];
    out.append(buf, std::to_chars(buf, buf + sizeof buf, v).ptr);
}

std::string infoText(const Terrain& t) {
    const Bounds& b = t.bounds();
    std::string s = "eng-map " + std::to_string(kFormat) + "\n";
    s += "min " + std::to_string(b.min.x) + " " + std::to_string(b.min.z) + "\n";
    s += "size " + std::to_string(b.width) + " " + std::to_string(b.depth) + "\n";
    s += "base " + (t.base().name.empty() ? "none" : t.base().name) + "\nend\n";
    return s;
}

std::string chunkText(const Terrain& t, ChunkCoord c) {
    static const Terrain::Chunk kBlank{};
    const Terrain::Chunk* chunk = t.chunk(c);
    if (!chunk) chunk = &kBlank;
    std::string s;
    s.reserve(8192);
    s += "eng-map-chunk " + std::to_string(kFormat) + "\nchunk " + std::to_string(c.x) + " " + std::to_string(c.z) + "\n";
    auto grid = [&](const char* name, const auto& values, int side) {
        s += name;
        s += '\n';
        for (int z = 0; z < side; ++z)
            for (int x = 0; x < side; ++x) {
                addNumber(s, values[size_t(z * side + x)]);
                s += x + 1 < side ? ' ' : '\n';
            }
    };
    grid("heights", chunk->heights, kChunkPoints);
    grid("tags", chunk->tags, kChunkTiles);
    grid("paint", chunk->paint, kChunkTiles);
    s += "end\n";
    return s;
}

struct Pending {
    std::string name, text;
    fs::path to() const { return name; }
    fs::path temporary() const { return name + ".tmp"; }
};

bool writeAll(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(text.data(), std::streamsize(text.size()));
    f.flush();
    bool ok = f.good();
    f.close();
    return ok && !f.fail();
}

// On Windows a virus scanner or another editor can hold a file for a moment.
std::error_code renameOver(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    for (int tries = 0; tries < 10; ++tries) {
        fs::rename(from, to, ec);
        if (!ec) return ec;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return ec;
}

// How many of `files` are in place; all of them, or `errors` has the reason.
size_t writeFiles(const fs::path& folder, const std::vector<Pending>& files, MapErrors& errors) {
    std::error_code ignored;
    for (size_t i = 0; i < files.size(); ++i)
        if (!writeAll(folder / files[i].temporary(), files[i].text)) {
            for (size_t k = 0; k <= i; ++k) fs::remove(folder / files[k].temporary(), ignored);
            errors.push_back({files[i].name, 0, "couldn't be written (is the disk full, or the folder read-only?). Nothing was saved."});
            return 0;
        }
    for (size_t i = 0; i < files.size(); ++i)
        if (std::error_code ec = renameOver(folder / files[i].temporary(), folder / files[i].to())) {
            for (size_t k = i; k < files.size(); ++k) fs::remove(folder / files[k].temporary(), ignored);
            errors.push_back({files[i].name, 0,
                              "couldn't be replaced (" + ec.message() + "). Saved " + std::to_string(i) + " of " +
                                  std::to_string(files.size()) + " files; the rest are as they were."});
            return i;
        }
    return files.size();
}

bool readFile(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.clear();
    char buf[16384];
    while (f.read(buf, sizeof buf) || f.gcount() > 0) {
        out.append(buf, size_t(f.gcount()));
        if (out.size() > kMaxFileBytes) break;
    }
    return !f.bad();
}

// ── Reading ─────────────────────────────────────────────────────────────────

// Walks a file's lines. The first problem is kept, and everything after it fails.
class Reader {
public:
    Reader(std::string file, std::string_view text) : m_file(std::move(file)), m_text(text) {
        if (m_text.starts_with("\xEF\xBB\xBF")) m_text.remove_prefix(3);  // Notepad's mark
    }
    const std::optional<MapError>& error() const { return m_error; }
    bool fail(std::string message) {
        if (!m_error) m_error = MapError{m_file, m_line, std::move(message)};
        return false;
    }
    // The next line's words.
    bool next(const char* expected) {
        m_words.clear();
        if (m_error) return false;
        if (m_text.empty()) {
            m_line = 0;
            return fail(std::string("ends too early (expected ") + expected + ")");
        }
        ++m_line;
        size_t end = m_text.find('\n');
        std::string_view line = m_text.substr(0, end);
        m_text.remove_prefix(end == std::string_view::npos ? m_text.size() : end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.starts_with("<<<<<<<") || line.starts_with("=======") || line.starts_with(">>>>>>>"))
            return fail("two people's changes met here and git couldn't join them. Pick one version of this file "
                        "(git checkout --ours or --theirs), then open the map again");
        while (!line.empty()) {
            size_t n = std::min(line.find(' '), line.size());
            if (n) m_words.push_back(line.substr(0, n));
            line.remove_prefix(std::min(n + 1, line.size()));
        }
        return true;
    }
    bool word(const char* expected) {
        std::string quoted = std::string("the line \"") + expected + "\"";
        if (!next(quoted.c_str())) return false;
        return (m_words.size() == 1 && m_words[0] == expected) || fail("expected " + quoted);
    }
    bool number(std::string_view w, int lo, int hi, int& out) {
        auto [end, ec] = std::from_chars(w.data(), w.data() + w.size(), out);
        if (ec == std::errc::invalid_argument || (ec == std::errc() && end != w.data() + w.size()))
            return fail("\"" + std::string(w.substr(0, 24)) + "\" isn't a whole number");
        if (ec != std::errc() || out < lo || out > hi)
            return fail(std::string(w.substr(0, 24)) + " is out of range (" + std::to_string(lo) + " to " + std::to_string(hi) + ")");
        return true;
    }
    // "key a b"
    bool pair(const char* key, int lo, int hi, int& a, int& b) {
        std::string quoted = std::string("\"") + key + "\" and two numbers";
        if (!next(quoted.c_str())) return false;
        if (m_words.size() != 3 || m_words[0] != key) return fail("expected " + quoted);
        return number(m_words[1], lo, hi, a) && number(m_words[2], lo, hi, b);
    }
    bool header(const char* kind) {
        if (!next(kind)) return false;
        int version = 0;
        if (m_words.size() != 2 || m_words[0] != kind) return fail(std::string("isn't a map file (it should begin with \"") + kind + "\")");
        if (!number(m_words[1], 1, 1 << 30, version)) return false;
        return version == kFormat || fail("was saved by a newer editor (format " + std::to_string(version) + "; this one reads " +
                                          std::to_string(kFormat) + "). Update, then open the map again");
    }
    template <class T, size_t N>
    bool grid(const char* name, std::array<T, N>& out, int side) {
        if (!word(name)) return false;
        for (int z = 0; z < side; ++z) {
            std::string what = "row " + std::to_string(z + 1) + " of " + std::to_string(side) + " of the " + name;
            if (!next(what.c_str())) return false;
            if (m_words.size() != size_t(side))
                return fail(what + " has " + std::to_string(m_words.size()) + " numbers, not " + std::to_string(side));
            for (int x = 0; x < side; ++x) {
                int v = 0;
                if (!number(m_words[size_t(x)], std::numeric_limits<T>::min(), std::numeric_limits<T>::max(), v)) return false;
                out[size_t(z * side + x)] = T(v);
            }
        }
        return true;
    }
    bool finish() {
        if (!word("end")) return false;
        while (!m_text.empty())
            if (!next("nothing") || (!m_words.empty() && !fail("there's more after \"end\""))) return false;
        return true;
    }
    const std::vector<std::string_view>& words() const { return m_words; }

private:
    std::string m_file;
    std::string_view m_text;
    int m_line = 0;
    std::vector<std::string_view> m_words;
    std::optional<MapError> m_error;
};

bool readInfo(Reader& r, Bounds& b, std::string& base) {
    if (!r.header("eng-map") || !r.pair("min", -kMaxChunkCoord, kMaxChunkCoord, b.min.x, b.min.z) ||
        !r.pair("size", 1, kMaxChunksPerSide, b.width, b.depth) || !r.next("\"base\" and a name"))
        return false;
    if (r.words().size() != 2 || r.words()[0] != "base") return r.fail("expected \"base\" and a name");
    base = r.words()[1] == "none" ? std::string() : std::string(r.words()[1]);
    return r.finish();
}

bool readChunk(Reader& r, ChunkCoord named, Terrain::Chunk& chunk) {
    ChunkCoord c;
    if (!r.header("eng-map-chunk") || !r.pair("chunk", -2 * kMaxChunkCoord, 2 * kMaxChunkCoord, c.x, c.z)) return false;
    if (c != named)
        return r.fail("holds chunk " + std::to_string(c.x) + " " + std::to_string(c.z) + ", so it should be called " + chunkFileName(c) +
                      " (was it copied or renamed?)");
    return r.grid("heights", chunk.heights, kChunkPoints) && r.grid("tags", chunk.tags, kChunkTiles) &&
           r.grid("paint", chunk.paint, kChunkTiles) && r.finish();
}

// "chunk_x0_z-1.txt", spelled exactly as chunkFileName would.
std::optional<ChunkCoord> chunkOfName(const std::string& name) {
    ChunkCoord c;
    const char *p = name.data(), *end = p + name.size();
    if (!name.starts_with("chunk_x")) return std::nullopt;
    auto x = std::from_chars(p + 7, end, c.x);
    if (x.ec != std::errc() || end - x.ptr < 3 || std::string_view(x.ptr, 2) != "_z") return std::nullopt;
    auto z = std::from_chars(x.ptr + 2, end, c.z);
    if (z.ec != std::errc() || chunkFileName(c) != name) return std::nullopt;
    return c;
}

}  // namespace

std::string MapError::text() const {
    std::string s = file;
    if (line) s += ", line " + std::to_string(line);
    return s.empty() ? message : s + ": " + message;
}

std::string mapNameProblem(std::string_view name) {
    if (name.empty()) return "Give the map a name.";
    if (name.size() > 48) return "That name is too long.";
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return "Use only a-z, 0-9, - and _ (small letters, so the folder is the same on Windows and Linux).";
    bool device = name == "con" || name == "prn" || name == "aux" || name == "nul" ||
                  (name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt")) && name[3] >= '0' && name[3] <= '9');
    return device ? "Windows keeps that name for itself. Pick another." : "";
}

std::string chunkFileName(ChunkCoord c) { return "chunk_x" + std::to_string(c.x) + "_z" + std::to_string(c.z) + ".txt"; }

std::string pathText(const fs::path& p) {
    auto s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}
fs::path pathFromText(std::string_view utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

bool MapFolder::isMap(const fs::path& folder) {
    std::error_code ec;
    return fs::is_regular_file(folder / kInfoName, ec);
}

bool MapFolder::create(const fs::path& folder, const Terrain& terrain, MapErrors& errors) {
    std::error_code ec;
    if (terrain.empty()) return errors.push_back({"", 0, "There's no ground to save."}), false;
    if (fs::exists(folder, ec) && !(fs::is_directory(folder, ec) && fs::is_empty(folder, ec)))
        return errors.push_back({pathText(folder), 0, "is already there and isn't an empty folder. Pick another name."}), false;
    fs::create_directories(folder, ec);
    if (ec) return errors.push_back({pathText(folder), 0, "couldn't make the folder (" + ec.message() + ")"}), false;

    // map.txt last: a folder without one isn't a map yet.
    std::vector<Pending> files;
    MapFolder made;
    made.m_path = folder;
    const Bounds& b = terrain.bounds();
    for (int z = b.min.z; z < b.min.z + b.depth; ++z)
        for (int x = b.min.x; x < b.min.x + b.width; ++x)
            if (uint64_t content = terrain.chunkHash({x, z})) {
                files.push_back({chunkFileName({x, z}), chunkText(terrain, {x, z})});
                made.m_files[{x, z}] = {textHash(files.back().text), content};
            }
    files.push_back({kInfoName, infoText(terrain)});
    made.m_info = textHash(files.back().text);
    if (writeFiles(folder, files, errors) != files.size()) return false;
    *this = std::move(made);
    return true;
}

bool MapFolder::load(const fs::path& folder, Terrain& terrain, MapErrors& errors, const BaseGround& base) {
    const size_t before = errors.size();
    MapFolder loaded;
    loaded.m_path = folder;
    std::string text;
    Bounds bounds;
    std::string baseName;
    if (!isMap(folder)) return errors.push_back({pathText(folder), 0, "isn't a map (there's no map.txt in it)"}), false;
    if (!readFile(folder / kInfoName, text)) return errors.push_back({kInfoName, 0, "couldn't be read"}), false;
    Reader info(kInfoName, text);
    if (!readInfo(info, bounds, baseName)) return errors.push_back(*info.error()), false;
    if (baseName != base.name)
        return errors.push_back({kInfoName, 0,
                                 baseName.empty() ? "this map stands on its own, but was opened as changes to \"" + base.name + "\""
                                                  : "this map holds changes to the ground \"" + baseName +
                                                        "\", so it only opens in the game that makes that ground"}),
               false;
    loaded.m_info = textHash(text);

    // Sorted, so the errors come in the same order everywhere.
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) names.push_back(pathText(it->path().filename()));
    if (ec) return errors.push_back({pathText(folder), 0, "couldn't be listed (" + ec.message() + ")"}), false;
    std::sort(names.begin(), names.end());

    Terrain ground(bounds, base);
    for (const std::string& name : names) {
        if (errors.size() >= before + kMaxErrors) {
            errors.push_back({"", 0, "(and more)"});
            break;
        }
        // Only .txt files are the map's: a readme.md or an editor's leftovers may lie beside them.
        if (name == kInfoName || !lower(name).ends_with(".txt")) continue;
        auto c = chunkOfName(name);
        if (!c) {
            auto meant = chunkOfName(lower(name));
            errors.push_back({name, 0, meant ? "should be called " + lower(name) + " (capitals count on Linux)"
                                             : "isn't a file this editor knows. If it isn't part of the map, move it out of the folder"});
            continue;
        }
        if (!bounds.contains(*c)) {
            errors.push_back({name, 0, "lies outside the map's size in map.txt"});
            continue;
        }
        if (!readFile(folder / pathFromText(name), text)) {
            errors.push_back({name, 0, "couldn't be read"});
            continue;
        }
        Reader r(name, text);
        Terrain::Chunk chunk;
        if (!readChunk(r, *c, chunk)) {
            errors.push_back(*r.error());
            continue;
        }
        ground.setChunk(*c, &chunk);
        loaded.m_files[*c] = {textHash(text), ground.chunkHash(*c)};
    }
    if (errors.size() != before) return false;
    terrain = std::move(ground);
    *this = std::move(loaded);
    return true;
}

std::vector<ChunkCoord> MapFolder::unsaved(const Terrain& terrain) const {
    std::vector<ChunkCoord> out;
    const Bounds& b = terrain.bounds();
    for (int z = b.min.z; z < b.min.z + b.depth; ++z)
        for (int x = b.min.x; x < b.min.x + b.width; ++x) {
            auto it = m_files.find({x, z});
            if (terrain.chunkHash({x, z}) != (it == m_files.end() ? 0 : it->second.content)) out.push_back({x, z});
        }
    return out;
}

std::vector<ChunkCoord> MapFolder::chunksOnDisk() const {
    std::vector<ChunkCoord> out;
    for (const auto& [c, f] : m_files) out.push_back(c);
    return out;
}

bool MapFolder::save(const Terrain& terrain, MapErrors& errors) {
    const size_t before = errors.size();
    std::vector<ChunkCoord> chunks = unsaved(terrain);
    if (chunks.empty()) return true;
    std::string text;
    if (!readFile(m_path / kInfoName, text) || textHash(text) != m_info)
        return errors.push_back({kInfoName, 0, "was changed or removed by something else since the map was opened"}), false;
    std::vector<Pending> files;
    for (ChunkCoord c : chunks) {
        std::string name = chunkFileName(c);
        auto it = m_files.find(c);
        std::error_code ec;
        bool there = fs::exists(m_path / name, ec);
        bool same = it == m_files.end() ? !there : there && readFile(m_path / name, text) && textHash(text) == it->second.file;
        if (!same) errors.push_back({name, 0, "was changed by something else since the map was opened"});
        files.push_back({std::move(name), chunkText(terrain, c)});
    }
    if (errors.size() != before) return false;
    size_t done = writeFiles(m_path, files, errors);
    for (size_t i = 0; i < done; ++i) m_files[chunks[i]] = {textHash(files[i].text), terrain.chunkHash(chunks[i])};
    return done == files.size();
}

bool MapFolder::writeSnapshot(const fs::path& folder, const Terrain& terrain, const std::vector<ChunkCoord>& chunks, MapErrors& errors) {
    // Written beside the old one and swapped in, so there's always a whole one.
    fs::path fresh = folder;
    fresh += ".new";
    std::error_code ec;
    fs::remove_all(fresh, ec);
    fs::create_directories(fresh, ec);
    if (ec) return errors.push_back({pathText(fresh), 0, "couldn't make the folder (" + ec.message() + ")"}), false;
    std::vector<Pending> files;
    for (ChunkCoord c : chunks) files.push_back({chunkFileName(c), chunkText(terrain, c)});
    files.push_back({kInfoName, infoText(terrain)});
    if (writeFiles(fresh, files, errors) != files.size()) return false;
    fs::remove_all(folder, ec);
    if ((ec = renameOver(fresh, folder))) return errors.push_back({pathText(folder), 0, "couldn't be replaced (" + ec.message() + ")"}), false;
    return true;
}

}  // namespace eng::map
