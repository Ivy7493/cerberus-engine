#include "eng/map/MapFolder.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace eng::map {

namespace {

constexpr int kFormat = 1;
constexpr size_t kMaxFileBytes = size_t(64) << 20;  // a full chunk is about 10 KB, an object 0.1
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

// 1500 -> "1.5"
void addDecimal(std::string& out, int v) {
    if (v < 0) out += '-', v = -v;
    addNumber(out, v / kThousand);
    if (int rest = v % kThousand) {
        char digits[4] = {'.', char('0' + rest / 100), char('0' + rest / 10 % 10), char('0' + rest % 10)};
        size_t n = 4;
        while (digits[n - 1] == '0') --n;
        out.append(digits, n);
    }
}
void addLine(std::string& out, const char* key, std::initializer_list<int> thousandths) {
    out += key;
    for (int v : thousandths) out += ' ', addDecimal(out, v);
    out += '\n';
}
void addColor(std::string& out, const char* key, glm::ivec3 c) {
    out += key;
    for (int i = 0; i < 3; ++i) out += ' ', addNumber(out, c[i]);
    out += '\n';
}

constexpr const char* kTypeNames[] = {"object", "blocker", "light"};

// Always the same lines in the same order, by id: two people's changes to
// different items are different places in the file, so git joins them.
std::string itemsText(const Items& items) {
    std::string s = "eng-map-objects " + std::to_string(kFormat) + "\n\n";
    for (const auto& [id, item] : items) {
        s += kTypeNames[int(item.type)];
        s += ' ';
        for (int shift = 44; shift >= 0; shift -= 4) s += "0123456789abcdef"[id >> shift & 15];
        s += '\n';
        if (item.type == Item::Type::Object) s += "kind " + item.kind + "\n";
        addLine(s, "at", {item.x, item.z});
        addLine(s, item.followsGround ? "above-ground" : "height", {item.y});
        if (item.type != Item::Type::Light) addLine(s, "turn", {item.turn});
        if (item.type == Item::Type::Object) {
            addLine(s, "scale", {item.scale});
            s += item.boxes ? "boxes " + std::to_string(item.boxes->size()) + "\n" : "boxes usual\n";
            if (item.boxes)
                for (const Box& b : *item.boxes) addLine(s, "box", {b.center.x, b.center.y, b.center.z, b.size.x, b.size.y, b.size.z, b.turn});
        } else if (item.type == Item::Type::Blocker) {
            addLine(s, "size", {item.size.x, item.size.y, item.size.z});
        } else {
            addColor(s, "color", item.color);
            addLine(s, "reach", {item.reach});
            addLine(s, "strength", {item.strength});
        }
        s += '\n';
    }
    return s + "end\n";
}

std::string skyText(const std::optional<Sky>& sky) {
    std::string s = "eng-map-sky " + std::to_string(kFormat) + "\n";
    if (!sky) return s + "usual\nend\n";
    s += "own\n";
    addLine(s, "sun-turn", {sky->sunTurn});
    addLine(s, "sun-height", {sky->sunHeight});
    addColor(s, "sun-color", sky->sunColor);
    addLine(s, "sun-strength", {sky->sunStrength});
    addColor(s, "light-above", sky->above);
    addColor(s, "light-below", sky->below);
    addColor(s, "sky", sky->sky);
    addLine(s, "fog", {sky->fogStart, sky->fogEnd});
    addLine(s, "mist", {sky->mistTop, sky->mistDepth});
    return s + "end\n";
}

std::string fileText(const Map& map, const std::string& name) {
    if (name == kItemsFileName) return itemsText(map.items);
    if (name == kSkyFileName) return skyText(map.sky);
    return chunkText(map.ground, *chunkOfFileName(name));
}
// 0 = nothing in it, so no file is needed.
uint64_t contentHash(const Map& map, const std::string& name) {
    if (name == kItemsFileName) return map.items.empty() ? 0 : textHash(itemsText(map.items));
    if (name == kSkyFileName) return map.sky ? textHash(skyText(map.sky)) : 0;
    return map.ground.chunkHash(*chunkOfFileName(name));
}
// Every file the map could have but map.txt.
std::vector<std::string> fileNames(const Bounds& b) {
    std::vector<std::string> out{kItemsFileName, kSkyFileName};
    for (int z = b.min.z; z < b.min.z + b.depth; ++z)
        for (int x = b.min.x; x < b.min.x + b.width; ++x) out.push_back(chunkFileName({x, z}));
    return out;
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
    // Up to three decimals, in thousandths.
    bool decimal(std::string_view w, int lo, int hi, int& out) {
        std::string shown(w.substr(0, 24));
        const bool minus = w.starts_with('-');
        if (minus) w.remove_prefix(1);
        size_t dot = std::min(w.find('.'), w.size());
        std::string_view whole = w.substr(0, dot), rest = w.substr(std::min(dot + 1, w.size()));
        auto digits = [](std::string_view s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string_view::npos; };
        if (!digits(whole) || (dot < w.size() && !digits(rest))) return fail("\"" + shown + "\" isn't a number");
        if (rest.size() > 3) return fail(shown + " has more than three decimals");
        int64_t v = 0;
        for (char c : whole.substr(0, 12)) v = v * 10 + (c - '0');
        for (size_t i = 0; i < 3; ++i) v = v * 10 + (i < rest.size() ? rest[i] - '0' : 0);
        if (minus) v = -v;
        if (whole.size() > 12 || v < lo || v > hi) {
            std::string range;
            addDecimal(range, lo), range += " to ", addDecimal(range, hi);
            return fail(shown + " is out of range (" + range + ")");
        }
        out = int(v);
        return true;
    }
    // "key" and as many numbers as `out` has places for: decimals, or whole ones.
    bool values(const char* key, int lo, int hi, std::initializer_list<int*> out, bool whole = false) {
        std::string quoted = std::string("\"") + key + "\" and " + (out.size() == 1 ? "a number" : std::to_string(out.size()) + " numbers");
        if (!next(quoted.c_str())) return false;
        if (m_words.size() != out.size() + 1 || m_words[0] != key) return fail("expected " + quoted);
        size_t i = 1;
        for (int* v : out)
            if (std::string_view w = m_words[i++]; !(whole ? number(w, lo, hi, *v) : decimal(w, lo, hi, *v))) return false;
        return true;
    }
    bool color(const char* key, glm::ivec3& c) { return values(key, 0, 255, {&c.x, &c.y, &c.z}, true); }
    // The next line that isn't blank.
    bool nextItem(const char* expected) {
        do {
            if (!next(expected)) return false;
        } while (m_words.empty());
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
    bool finish() { return word("end") && nothingMore(); }
    bool nothingMore() {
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

bool readItem(Reader& r, Item& item) {
    using Type = Item::Type;
    constexpr int kFar = kMaxItemPos;
    if (item.type == Type::Object) {
        if (!r.next("\"kind\" and a name")) return false;
        if (r.words().size() != 2 || r.words()[0] != "kind") return r.fail("expected \"kind\" and a name");
        item.kind = r.words()[1];
        if (!validKind(item.kind)) return r.fail("\"" + item.kind.substr(0, 24) + "\" can't be a kind (use a-z, 0-9, -, _ and /)");
    }
    if (!r.values("at", -kFar, kFar, {&item.x, &item.z}) || !r.next("\"above-ground\" or \"height\"")) return false;
    if (r.words().size() != 2 || (r.words()[0] != "above-ground" && r.words()[0] != "height"))
        return r.fail("expected \"above-ground\" or \"height\", and a number");
    item.followsGround = r.words()[0] == "above-ground";
    if (!r.decimal(r.words()[1], -kFar, kFar, item.y)) return false;
    if (item.type != Type::Light && !r.values("turn", 0, kFullTurn - 1, {&item.turn})) return false;
    if (item.type == Type::Blocker) return r.values("size", 1, kMaxItemSize, {&item.size.x, &item.size.y, &item.size.z});
    if (item.type == Type::Light)
        return r.color("color", item.color) && r.values("reach", 1, kMaxItemSize, {&item.reach}) &&
               r.values("strength", 0, kMaxLightStrength, {&item.strength});
    if (!r.values("scale", kMinItemScale, kMaxItemScale, {&item.scale}) || !r.next("\"boxes\"")) return false;
    if (r.words().size() != 2 || r.words()[0] != "boxes") return r.fail("expected \"boxes\", and \"usual\" or how many");
    if (r.words()[1] == "usual") return true;
    int count = 0;
    if (!r.number(r.words()[1], 0, kMaxItemBoxes, count)) return false;
    item.boxes.emplace(size_t(count));
    for (Box& b : *item.boxes) {
        int* v[] = {&b.center.x, &b.center.y, &b.center.z, &b.size.x, &b.size.y, &b.size.z, &b.turn};
        if (!r.values("box", -kFar, kFar, {v[0], v[1], v[2], v[3], v[4], v[5], v[6]})) return false;
        if (b.size.x < 1 || b.size.y < 1 || b.size.z < 1 || std::max({b.size.x, b.size.y, b.size.z}) > kMaxItemSize)
            return r.fail("a box's size (its 4th to 6th numbers) must be more than 0, and 10000 at most");
        if (b.turn < 0 || b.turn >= kFullTurn) return r.fail("a box's turn (its last number) must be from 0 to under 360");
    }
    return true;
}

bool readItems(Reader& r, Items& items) {
    if (!r.header("eng-map-objects")) return false;
    for (;;) {
        if (!r.nextItem("\"object\", \"blocker\", \"light\" or \"end\"")) return false;
        const auto& w = r.words();
        if (w.size() == 1 && w[0] == "end") return r.nothingMore();
        Item item;
        size_t type = size_t(std::find(std::begin(kTypeNames), std::end(kTypeNames), w[0]) - std::begin(kTypeNames));
        if (w.size() != 2 || type == std::size(kTypeNames)) return r.fail("expected \"object\", \"blocker\" or \"light\" and its id, or \"end\"");
        item.type = Item::Type(type);
        ItemId id = 0;
        std::string_view hex = w[1];
        if (hex.size() != 12 || hex.find_first_not_of("0123456789abcdef") != std::string_view::npos ||
            std::from_chars(hex.data(), hex.data() + hex.size(), id, 16).ec != std::errc() || !id)
            return r.fail("\"" + std::string(hex.substr(0, 24)) + "\" isn't an id (12 of 0-9 and a-f)");
        if (items.contains(id)) return r.fail("there are two things with the id " + std::string(hex) + ". Delete one, or change one digit of its id");
        if (!readItem(r, item)) return false;
        items.emplace(id, std::move(item));
    }
}

bool readSky(Reader& r, std::optional<Sky>& out) {
    if (!r.header("eng-map-sky") || !r.next("\"own\" or \"usual\"")) return false;
    if (r.words().size() != 1 || (r.words()[0] != "own" && r.words()[0] != "usual")) return r.fail("expected \"own\" or \"usual\"");
    out.reset();
    if (r.words()[0] == "usual") return r.finish();
    Sky s;
    constexpr int kFar = kMaxItemPos;
    if (!r.values("sun-turn", 0, kFullTurn - 1, {&s.sunTurn}) || !r.values("sun-height", -90 * kThousand, 90 * kThousand, {&s.sunHeight}) ||
        !r.color("sun-color", s.sunColor) || !r.values("sun-strength", 0, kMaxSunStrength, {&s.sunStrength}) ||
        !r.color("light-above", s.above) || !r.color("light-below", s.below) || !r.color("sky", s.sky) ||
        !r.values("fog", 0, kFar, {&s.fogStart, &s.fogEnd}) || !r.values("mist", -kFar, kFar, {&s.mistTop, &s.mistDepth}))
        return false;
    if (s.mistDepth < 0) return r.fail("the mist's depth (its second number) can't be under 0");
    out = s;
    return r.finish();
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

std::optional<ChunkCoord> chunkOfFileName(std::string_view name) {
    ChunkCoord c;
    const char *p = name.data(), *end = p + name.size();
    if (!name.starts_with("chunk_x")) return std::nullopt;
    auto x = std::from_chars(p + 7, end, c.x);
    if (x.ec != std::errc() || end - x.ptr < 3 || std::string_view(x.ptr, 2) != "_z") return std::nullopt;
    auto z = std::from_chars(x.ptr + 2, end, c.z);
    if (z.ec != std::errc() || chunkFileName(c) != name) return std::nullopt;
    return c;
}

std::string pathText(const fs::path& p) {
    auto s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}
fs::path pathFromText(std::string_view utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

bool MapFolder::isMap(const fs::path& folder) {
    std::error_code ec;
    return fs::is_regular_file(folder / kInfoName, ec);
}

bool MapFolder::create(const fs::path& folder, const Map& map, MapErrors& errors) {
    std::error_code ec;
    if (map.ground.empty()) return errors.push_back({"", 0, "There's no ground to save."}), false;
    if (fs::exists(folder, ec) && !(fs::is_directory(folder, ec) && fs::is_empty(folder, ec)))
        return errors.push_back({pathText(folder), 0, "is already there and isn't an empty folder. Pick another name."}), false;
    fs::create_directories(folder, ec);
    if (ec) return errors.push_back({pathText(folder), 0, "couldn't make the folder (" + ec.message() + ")"}), false;

    // map.txt last: a folder without one isn't a map yet.
    std::vector<Pending> files;
    MapFolder made;
    made.m_path = folder;
    for (const std::string& name : fileNames(map.ground.bounds()))
        if (uint64_t content = contentHash(map, name)) {
            files.push_back({name, fileText(map, name)});
            made.m_files[name] = {textHash(files.back().text), content};
        }
    files.push_back({kInfoName, infoText(map.ground)});
    made.m_info = textHash(files.back().text);
    if (writeFiles(folder, files, errors) != files.size()) return false;
    *this = std::move(made);
    return true;
}

bool MapFolder::load(const fs::path& folder, Map& map, MapErrors& errors, const BaseGround& base) {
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

    Map read;
    read.ground = Terrain(bounds, base);
    for (const std::string& name : names) {
        if (errors.size() >= before + kMaxErrors) {
            errors.push_back({"", 0, "(and more)"});
            break;
        }
        // Only .txt files are the map's: a readme.md or an editor's leftovers may lie beside them.
        if (name == kInfoName || !lower(name).ends_with(".txt")) continue;
        auto known = [](const std::string& n) { return n == kItemsFileName || n == kSkyFileName || chunkOfFileName(n); };
        if (!known(name)) {
            bool meant = known(lower(name));
            errors.push_back({name, 0, meant ? "should be called " + lower(name) + " (capitals count on Linux)"
                                             : "isn't a file this editor knows. If it isn't part of the map, move it out of the folder"});
            continue;
        }
        auto c = chunkOfFileName(name);
        if (c && !bounds.contains(*c)) {
            errors.push_back({name, 0, "lies outside the map's size in map.txt"});
            continue;
        }
        if (!readFile(folder / pathFromText(name), text)) {
            errors.push_back({name, 0, "couldn't be read"});
            continue;
        }
        Reader r(name, text);
        Terrain::Chunk chunk;
        if (!(c ? readChunk(r, *c, chunk) : name == kItemsFileName ? readItems(r, read.items) : readSky(r, read.sky))) {
            errors.push_back(*r.error());
            continue;
        }
        if (c) read.ground.setChunk(*c, &chunk);
        loaded.m_files[name] = {textHash(text), contentHash(read, name)};
    }
    if (errors.size() != before) return false;
    map = std::move(read);
    *this = std::move(loaded);
    return true;
}

std::vector<std::string> MapFolder::unsaved(const Map& map) const {
    std::vector<std::string> out;
    for (std::string& name : fileNames(map.ground.bounds())) {
        auto it = m_files.find(name);
        if (contentHash(map, name) != (it == m_files.end() ? 0 : it->second.content)) out.push_back(std::move(name));
    }
    return out;
}

std::vector<std::string> MapFolder::filesOnDisk() const {
    std::vector<std::string> out;
    for (const auto& [name, f] : m_files) out.push_back(name);
    return out;
}

bool MapFolder::save(const Map& map, MapErrors& errors) {
    const size_t before = errors.size();
    std::vector<std::string> names = unsaved(map);
    if (names.empty()) return true;
    std::string text;
    if (!readFile(m_path / kInfoName, text) || textHash(text) != m_info)
        return errors.push_back({kInfoName, 0, "was changed or removed by something else since the map was opened"}), false;
    std::vector<Pending> files;
    for (const std::string& name : names) {
        auto it = m_files.find(name);
        std::error_code ec;
        bool there = fs::exists(m_path / name, ec);
        bool same = it == m_files.end() ? !there : there && readFile(m_path / name, text) && textHash(text) == it->second.file;
        if (!same) errors.push_back({name, 0, "was changed by something else since the map was opened"});
        files.push_back({name, fileText(map, name)});
    }
    if (errors.size() != before) return false;
    size_t done = writeFiles(m_path, files, errors);
    for (size_t i = 0; i < done; ++i) m_files[names[i]] = {textHash(files[i].text), contentHash(map, names[i])};
    return done == files.size();
}

bool MapFolder::writeSnapshot(const fs::path& folder, const Map& map, const std::vector<std::string>& names, MapErrors& errors) {
    // Written beside the old one and swapped in, so there's always a whole one.
    fs::path fresh = folder;
    fresh += ".new";
    std::error_code ec;
    fs::remove_all(fresh, ec);
    fs::create_directories(fresh, ec);
    if (ec) return errors.push_back({pathText(fresh), 0, "couldn't make the folder (" + ec.message() + ")"}), false;
    std::vector<Pending> files;
    for (const std::string& name : names) files.push_back({name, fileText(map, name)});
    files.push_back({kInfoName, infoText(map.ground)});
    if (writeFiles(fresh, files, errors) != files.size()) return false;
    fs::remove_all(folder, ec);
    if ((ec = renameOver(fresh, folder))) return errors.push_back({pathText(folder), 0, "couldn't be replaced (" + ec.message() + ")"}), false;
    return true;
}

}  // namespace eng::map
