#pragma once

#include "eng/editor/History.h"
#include "eng/map/MapFolder.h"
#include "eng/map/Terrain.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace eng::editor {

// The map being edited: its contents, its folder, undo, and what's unsaved.
// Tools change it and say so; everything about files lives here. (Later kinds
// of content, like placed objects, belong beside the terrain.)
class MapDocument {
public:
    // Called with the chunks that look different now; and with a whole new map.
    std::function<void(const map::Terrain&, const std::vector<map::ChunkCoord>&)> chunksChanged;
    std::function<void(const map::Terrain&)> opened;

    explicit MapDocument(map::BaseGround base = {}, float autosaveSeconds = 30.0f)
        : m_base(std::move(base)), m_autosaveSeconds(autosaveSeconds) {}
    MapDocument(const MapDocument&) = delete;  // undo steps point back at it
    MapDocument& operator=(const MapDocument&) = delete;

    bool isOpen() const { return !m_terrain.empty(); }
    std::string name() const;
    const std::filesystem::path& path() const { return m_folder.path(); }

    // ── For tools ──
    const map::Terrain& terrain() const { return m_terrain; }
    map::Terrain& terrain() { return m_terrain; }
    void groundChanged(const map::PointRect& points);  // after every change to it, undo's too
    History history;

    // ── Files ── (false: `errors` says why, and the map is as it was)
    bool create(const std::filesystem::path& folder, map::Bounds bounds, map::MapErrors& errors);
    bool open(const std::filesystem::path& folder, map::MapErrors& errors);
    bool save(map::MapErrors& errors);
    bool saveAs(const std::filesystem::path& folder, map::MapErrors& errors);
    bool unsaved() const { return m_unsaved; }

    // Every so often, the unsaved chunks go to .autosave/<map> beside the map's
    // folder (never into the map; git ignores it). Saving removes them.
    // `busy`: something is half-way through changing the map. True when it autosaved.
    bool tick(float seconds, bool busy, map::MapErrors& errors);
    bool hasAutosave() const;  // left by a session that ended without saving
    bool restoreAutosave(map::MapErrors& errors);
    void dropAutosave();

private:
    std::filesystem::path autosavePath() const;
    void adopt(map::Terrain terrain, map::MapFolder folder);

    map::BaseGround m_base;
    float m_autosaveSeconds;
    map::Terrain m_terrain;
    map::MapFolder m_folder;
    bool m_unsaved = false, m_recount = false;
    bool m_autosaved = false;       // ours is on disk
    bool m_autosaveStale = false;   // and there's been a change since
    float m_sinceAutosave = 0.0f;
};

}  // namespace eng::editor
