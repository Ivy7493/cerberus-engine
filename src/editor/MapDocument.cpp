#include "eng/editor/MapDocument.h"

#include <fstream>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace eng::editor {

using namespace eng::map;

namespace {

// Absolute, without a trailing slash, so it has a name and a parent.
fs::path tidy(const fs::path& p) {
    std::error_code ec;
    fs::path full = fs::absolute(p, ec).lexically_normal();
    return full.has_filename() ? full : full.parent_path();
}

}  // namespace

std::string MapDocument::name() const { return pathText(path().filename()); }

void MapDocument::groundChanged(const PointRect& points) {
    if (points.empty()) return;
    m_unsaved = m_recount = m_autosaveStale = true;
    if (chunksChanged) chunksChanged(m_terrain, chunksShowing(m_terrain.bounds(), points));
}

void MapDocument::adopt(Terrain terrain, MapFolder folder) {
    m_terrain = std::move(terrain);
    m_folder = std::move(folder);
    history.clear();
    m_unsaved = m_recount = m_autosaved = m_autosaveStale = false;
    m_sinceAutosave = 0.0f;
    if (opened) opened(m_terrain);
}

bool MapDocument::create(const fs::path& path, Bounds bounds, MapErrors& errors) {
    if (!bounds.valid()) return errors.push_back({"", 0, "That size isn't possible."}), false;
    Terrain terrain(bounds, m_base);
    MapFolder folder;
    if (!folder.create(tidy(path), terrain, errors)) return false;
    adopt(std::move(terrain), std::move(folder));
    dropAutosave();  // of an older map with the same name
    return true;
}

bool MapDocument::open(const fs::path& path, MapErrors& errors) {
    Terrain terrain;
    MapFolder folder;
    if (!folder.load(tidy(path), terrain, errors, m_base)) return false;
    adopt(std::move(terrain), std::move(folder));
    return true;
}

bool MapDocument::save(MapErrors& errors) {
    bool ok = m_folder.save(m_terrain, errors);
    m_unsaved = !m_folder.unsaved(m_terrain).empty();
    m_recount = false;
    if (ok) dropAutosave();
    return ok;
}

bool MapDocument::saveAs(const fs::path& path, MapErrors& errors) {
    MapFolder folder;
    if (!folder.create(tidy(path), m_terrain, errors)) return false;
    dropAutosave();  // the old place's
    m_folder = std::move(folder);
    dropAutosave();  // and any left at the new one
    m_unsaved = m_recount = false;
    return true;
}

fs::path MapDocument::autosavePath() const { return path().parent_path() / ".autosave" / path().filename(); }

bool MapDocument::tick(float seconds, bool busy, MapErrors& errors) {
    if (!isOpen() || busy) return false;
    if (m_recount) {
        m_recount = false;
        m_unsaved = !m_folder.unsaved(m_terrain).empty();
        if (!m_unsaved && m_autosaved) dropAutosave();  // undone back to what's saved
    }
    if (!m_unsaved || !m_autosaveStale) return false;
    m_sinceAutosave += seconds;
    if (m_sinceAutosave < m_autosaveSeconds) return false;
    m_sinceAutosave = 0.0f;
    fs::path to = autosavePath();
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    std::ofstream(to.parent_path() / ".gitignore", std::ios::binary) << "*\n";
    if (!MapFolder::writeSnapshot(to, m_terrain, m_folder.unsaved(m_terrain), errors)) return false;
    m_autosaved = true;
    m_autosaveStale = false;
    return true;
}

bool MapDocument::hasAutosave() const { return isOpen() && MapFolder::isMap(autosavePath()); }

bool MapDocument::restoreAutosave(MapErrors& errors) {
    Terrain saved;
    MapFolder folder;
    if (!folder.load(autosavePath(), saved, errors, m_base)) return false;
    if (saved.bounds() != m_terrain.bounds())
        return errors.push_back({"", 0, "The map has changed size since, so the unsaved work doesn't fit it any more."}), false;
    PointRect points;
    for (ChunkCoord c : folder.chunksOnDisk()) {
        m_terrain.setChunk(c, saved.chunk(c));
        points.add({c.x * kChunkPoints, c.z * kChunkPoints, (c.x + 1) * kChunkPoints - 1, (c.z + 1) * kChunkPoints - 1});
    }
    groundChanged(points);
    m_autosaved = true;
    m_autosaveStale = false;
    return true;
}

void MapDocument::dropAutosave() {
    std::error_code ec;
    if (isOpen()) fs::remove_all(autosavePath(), ec);
    m_autosaved = false;
    m_autosaveStale = m_unsaved;
    m_sinceAutosave = 0.0f;
}

}  // namespace eng::editor
