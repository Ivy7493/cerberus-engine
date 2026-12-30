#pragma once

// A map on disk: a folder with map.txt (its size), one text file per chunk
// that has anything in it, objects.txt (Items) and sky.txt (Sky) if it has
// those. The same bytes are written on every system: LF line ends, lower-case
// names. CRLF is accepted when reading (git on Windows). docs/map-editor.md
// has the whole format.
//
//   map.txt             chunk_x0_z-1.txt
//     eng-map 1           eng-map-chunk 1
//     min -2 -2           chunk 0 -1
//     size 4 4            heights      32 rows (north to south) of 32 numbers
//     base none           tags         16 rows of 16
//     end                 paint        16 rows of 16
//                         end

#include "eng/map/Items.h"
#include "eng/map/Sky.h"
#include "eng/map/Terrain.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace eng::map {

// All of a map.
struct Map {
    Terrain ground;
    Items items;
    std::optional<Sky> sky;  // none: the game's own
};

struct MapError {
    std::string file;  // name within the map, or a path; may be empty
    int line = 0;      // 0 = the file as a whole
    std::string message;
    std::string text() const;  // "chunk_x0_z0.txt, line 12: ..."
};
using MapErrors = std::vector<MapError>;

// Why this can't be a map's name, or empty if it can: lower-case letters,
// digits, '-' and '_', and nothing Windows reserves, so the folder is the same
// on every system.
std::string mapNameProblem(std::string_view name);

inline constexpr const char* kItemsFileName = "objects.txt";
inline constexpr const char* kSkyFileName = "sky.txt";
std::string chunkFileName(ChunkCoord c);
std::optional<ChunkCoord> chunkOfFileName(std::string_view name);  // only as chunkFileName spells it

// Paths as UTF-8 with forward slashes, for text on screen and back.
std::string pathText(const std::filesystem::path& p);
std::filesystem::path pathFromText(std::string_view utf8);

// The tie between a Map and its folder: what was loaded or last saved, so it
// knows what's unsaved and won't write over files that changed meanwhile.
// All of these return true on success; otherwise `errors` says why, and
// neither the map nor the files have changed (save says so if a disk failure
// stopped it half-way).
class MapFolder {
public:
    static bool isMap(const std::filesystem::path& folder);  // has a map.txt

    // Makes the folder, which must be new or empty, and writes the whole map.
    bool create(const std::filesystem::path& folder, const Map& map, MapErrors& errors);
    // Any broken or unknown file refuses the whole map. `base`: the ground the
    // game lays under it; its name must be the one the map was made over.
    bool load(const std::filesystem::path& folder, Map& map, MapErrors& errors, const BaseGround& base = {});
    // Writes the files that changed: all to temporary ones first, then renamed over.
    bool save(const Map& map, MapErrors& errors);

    const std::filesystem::path& path() const { return m_path; }
    std::vector<std::string> unsaved(const Map& map) const;  // the files that would change (never map.txt)
    std::vector<std::string> filesOnDisk() const;            // all but map.txt

    // A copy of these files alone (blank ones too), replacing what's at `folder`.
    static bool writeSnapshot(const std::filesystem::path& folder, const Map& map, const std::vector<std::string>& files, MapErrors& errors);

private:
    struct OnDisk {
        uint64_t file;     // hash of the text, CRs left out
        uint64_t content;  // of what it holds; 0 = nothing
    };
    std::filesystem::path m_path;
    std::map<std::string, OnDisk> m_files;
    uint64_t m_info = 0;  // map.txt's hash
};

}  // namespace eng::map
