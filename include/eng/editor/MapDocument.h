#pragma once

#include "eng/editor/History.h"
#include "eng/map/Items.h"
#include "eng/map/MapFolder.h"
#include "eng/map/Terrain.h"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace eng::editor {

// Items as they were before a change; nullopt = not there.
using ItemsBefore = std::map<map::ItemId, std::optional<map::Item>>;

// The map being edited: its contents, its folder, undo, and what's unsaved.
// Tools change it and say so; everything about files lives here.
class MapDocument {
public:
    // Called with the chunks that look different now; and with a whole new map.
    std::function<void(const map::Terrain&, const std::vector<map::ChunkCoord>&)> chunksChanged;
    std::function<void(const map::Terrain&)> opened;

    explicit MapDocument(map::BaseGround base = {}, float autosaveSeconds = 30.0f)
        : m_base(std::move(base)), m_autosaveSeconds(autosaveSeconds) {}
    MapDocument(const MapDocument&) = delete;  // undo steps point back at it
    MapDocument& operator=(const MapDocument&) = delete;

    bool isOpen() const { return !m_map.ground.empty(); }
    std::string name() const;
    const std::filesystem::path& path() const { return m_folder.path(); }

    // ── For tools ──
    const map::Terrain& terrain() const { return m_map.ground; }
    map::Terrain& terrain() { return m_map.ground; }
    void groundChanged(const map::PointRect& points);  // after every change to it, undo's too

    // Change them as you like while the mouse is down, calling itemsChanged()
    // after each change; then commitItems makes one step to undo out of it.
    const map::Items& items() const { return m_map.items; }
    map::Items& items() { return m_map.items; }
    void itemsChanged() { changed(); }
    void commitItems(std::string label, const ItemsBefore& before);  // (nothing if nothing's different)

    const std::optional<map::Sky>& sky() const { return m_map.sky; }
    void setSky(const std::optional<map::Sky>& sky);  // likewise: then commitSky
    void commitSky(std::string label, const std::optional<map::Sky>& before);

    History history;

    // How things are put down, the same in every tool.
    struct Snap {
        bool grid = false;
        int step = 500;  // thousandths of a tile
        int turnStep() const { return 15 * map::kThousand; }
    } snap;

    // ── Files ── (false: `errors` says why, and the map is as it was)
    bool create(const std::filesystem::path& folder, map::Bounds bounds, map::MapErrors& errors);
    bool open(const std::filesystem::path& folder, map::MapErrors& errors);
    bool save(map::MapErrors& errors);
    bool saveAs(const std::filesystem::path& folder, map::MapErrors& errors);
    bool unsaved() const { return m_unsaved; }

    // Every so often, the unsaved files go to .autosave/<map> beside the map's
    // folder (never into the map; git ignores it). Saving removes them.
    // `busy`: something is half-way through changing the map. True when it autosaved.
    bool tick(float seconds, bool busy, map::MapErrors& errors);
    bool hasAutosave() const;  // left by a session that ended without saving
    bool restoreAutosave(map::MapErrors& errors);
    void dropAutosave();

private:
    std::filesystem::path autosavePath() const;
    void adopt(map::Map map, map::MapFolder folder);
    void changed() { m_unsaved = m_recount = m_autosaveStale = true; }

    map::BaseGround m_base;
    float m_autosaveSeconds;
    map::Map m_map;
    map::MapFolder m_folder;
    bool m_unsaved = false, m_recount = false;
    bool m_autosaved = false;       // ours is on disk
    bool m_autosaveStale = false;   // and there's been a change since
    float m_sinceAutosave = 0.0f;
};

}  // namespace eng::editor
