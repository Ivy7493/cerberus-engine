#include "eng/editor/MapDocument.h"

#include <fstream>
#include <memory>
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
    changed();
    if (chunksChanged) chunksChanged(m_map.ground, chunksShowing(m_map.ground.bounds(), points));
}

void MapDocument::commitItems(std::string label, const ItemsBefore& before) {
    struct Change {
        ItemId id;
        std::optional<Item> before, after;
    };
    auto changes = std::make_shared<std::vector<Change>>();
    size_t bytes = sizeof(Change);
    for (const auto& [id, was] : before) {
        auto it = m_map.items.find(id);
        std::optional<Item> is = it == m_map.items.end() ? std::nullopt : std::optional(it->second);
        if (was == is) continue;
        for (const std::optional<Item>* i : {&was, &std::as_const(is)}) bytes += sizeof(Item) + (*i && (*i)->boxes ? (*i)->boxes->size() * sizeof(Box) : 0);
        changes->push_back({id, was, std::move(is)});
    }
    if (changes->empty()) return;
    auto apply = [this, changes](std::optional<Item> Change::*side) {
        for (const Change& c : *changes) {
            if (c.*side) m_map.items.insert_or_assign(c.id, *(c.*side));
            else m_map.items.erase(c.id);
        }
        changed();
    };
    history.push({std::move(label), [apply] { apply(&Change::before); }, [apply] { apply(&Change::after); }, bytes});
}

void MapDocument::setSky(const std::optional<Sky>& sky) {
    m_map.sky = sky;
    changed();
}
void MapDocument::commitSky(std::string label, const std::optional<Sky>& before) {
    if (before == m_map.sky) return;
    history.push({std::move(label), [this, before] { setSky(before); }, [this, after = m_map.sky] { setSky(after); }, 2 * sizeof(Sky)});
}

void MapDocument::adopt(Map map, MapFolder folder) {
    m_map = std::move(map);
    m_folder = std::move(folder);
    history.clear();
    m_unsaved = m_recount = m_autosaved = m_autosaveStale = false;
    m_sinceAutosave = 0.0f;
    if (opened) opened(m_map.ground);
}

bool MapDocument::create(const fs::path& path, Bounds bounds, MapErrors& errors) {
    if (!bounds.valid()) return errors.push_back({"", 0, "That size isn't possible."}), false;
    Map map;
    map.ground = Terrain(bounds, m_base);
    MapFolder folder;
    if (!folder.create(tidy(path), map, errors)) return false;
    adopt(std::move(map), std::move(folder));
    dropAutosave();  // of an older map with the same name
    return true;
}

bool MapDocument::open(const fs::path& path, MapErrors& errors) {
    Map map;
    MapFolder folder;
    if (!folder.load(tidy(path), map, errors, m_base)) return false;
    adopt(std::move(map), std::move(folder));
    return true;
}

bool MapDocument::save(MapErrors& errors) {
    bool ok = m_folder.save(m_map, errors);
    m_unsaved = !m_folder.unsaved(m_map).empty();
    m_recount = false;
    if (ok) dropAutosave();
    return ok;
}

bool MapDocument::saveAs(const fs::path& path, MapErrors& errors) {
    MapFolder folder;
    if (!folder.create(tidy(path), m_map, errors)) return false;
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
        m_unsaved = !m_folder.unsaved(m_map).empty();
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
    if (!MapFolder::writeSnapshot(to, m_map, m_folder.unsaved(m_map), errors)) return false;
    m_autosaved = true;
    m_autosaveStale = false;
    return true;
}

bool MapDocument::hasAutosave() const { return isOpen() && MapFolder::isMap(autosavePath()); }

bool MapDocument::restoreAutosave(MapErrors& errors) {
    Map saved;
    MapFolder folder;
    if (!folder.load(autosavePath(), saved, errors, m_base)) return false;
    if (saved.ground.bounds() != m_map.ground.bounds())
        return errors.push_back({"", 0, "The map has changed size since, so the unsaved work doesn't fit it any more."}), false;
    PointRect points;
    for (const std::string& name : folder.filesOnDisk()) {
        if (name == kItemsFileName) m_map.items = std::move(saved.items);
        else if (name == kSkyFileName) m_map.sky = saved.sky;
        else if (auto c = chunkOfFileName(name)) {
            m_map.ground.setChunk(*c, saved.ground.chunk(*c));
            points.add({c->x * kChunkPoints, c->z * kChunkPoints, (c->x + 1) * kChunkPoints - 1, (c->z + 1) * kChunkPoints - 1});
        }
    }
    changed();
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
