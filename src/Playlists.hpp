#pragma once
#include <Geode/Geode.hpp>
#include <vector>
#include <string>
#include <random>
#include <algorithm>

using namespace geode::prelude;

struct PlaylistData {
    std::string id;
    std::string name;
    bool shuffle = false;
    std::vector<std::string> items;
};

struct PlaylistStore {
    std::string activeId;
    size_t currentIndex = 0;
    std::vector<PlaylistData> playlists;

    static std::filesystem::path getFilePath() {
        auto p = std::filesystem::path(geode::utils::string::utf8ToWide((Mod::get()->getConfigDir() / "playlists.json").string()));
        std::filesystem::create_directories(p.parent_path());
        return p;
    }

    static PlaylistStore& get() {
        static PlaylistStore inst;
        static bool loaded = false;
        if (!loaded) {
            loaded = true;
            inst.load();
        }
        return inst;
    }

    void load() {
        playlists.clear();
        activeId.clear();
        currentIndex = 0;
        auto res = geode::utils::file::readJson(Mod::get()->getConfigDir() / "playlists.json");
        if (!res.isOk()) return;
        auto root = res.unwrap();
        if (root.contains("activeId") && root["activeId"].isString()) {
            activeId = root["activeId"].asString().unwrapOr("");
        }
        if (root.contains("playlists") && root["playlists"].isArray()) {
            for (auto const& item : root["playlists"].asArray().unwrap()) {
                PlaylistData pl;
                pl.id = item["id"].asString().unwrapOr("");
                pl.name = item["name"].asString().unwrapOr("Playlist");
                pl.shuffle = item["shuffle"].asBool().unwrapOr(false);
                if (item.contains("items") && item["items"].isArray()) {
                    for (auto const& v : item["items"].asArray().unwrap()) {
                        auto s = v.asString().unwrapOr("");
                        if (!s.empty()) pl.items.push_back(s);
                    }
                }
                if (!pl.id.empty()) playlists.push_back(std::move(pl));
            }
        }
    }

    void save() {
        matjson::Value root = matjson::Value::object();
        root["activeId"] = activeId;
        std::vector<matjson::Value> arr;
        for (auto const& pl : playlists) {
            matjson::Value obj = matjson::Value::object();
            obj["id"] = pl.id;
            obj["name"] = pl.name;
            obj["shuffle"] = pl.shuffle;
            std::vector<matjson::Value> itemsArr;
            for (auto const& s : pl.items) itemsArr.push_back(s);
            obj["items"] = itemsArr;
            arr.push_back(obj);
        }
        root["playlists"] = arr;
        (void)geode::utils::file::writeString(Mod::get()->getConfigDir() / "playlists.json", root.dump());
    }

    PlaylistData* findById(std::string const& id) {
        for (auto& pl : playlists) {
            if (pl.id == id) return &pl;
        }
        return nullptr;
    }

    PlaylistData* getActive() {
        if (activeId.empty()) return nullptr;
        auto* pl = findById(activeId);
        if (!pl) {
            activeId.clear();
            save();
        }
        return pl;
    }

    PlaylistData& createPlaylist() {
        PlaylistData pl;
        pl.id = "pl_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        pl.name = "Playlist #" + std::to_string(playlists.size() + 1);
        playlists.push_back(pl);
        save();
        return playlists.back();
    }

    std::string getCurrentOrFirstSource() {
        auto* pl = getActive();
        if (!pl || pl->items.empty()) return "";
        if (currentIndex >= pl->items.size()) currentIndex = 0;
        return pl->items[currentIndex];
    }

    std::string advanceAndGetNextSource() {
        auto* pl = getActive();
        if (!pl || pl->items.empty()) return "";
        if (pl->items.size() == 1) {
            currentIndex = 0;
            return pl->items[0];
        }
        if (pl->shuffle) {
            static std::mt19937 rng(std::random_device{}());
            std::uniform_int_distribution<size_t> dist(0, pl->items.size() - 1);
            size_t next = dist(rng);
            if (next == currentIndex) next = (currentIndex + 1) % pl->items.size();
            currentIndex = next;
        }
        else {
            currentIndex = (currentIndex + 1) % pl->items.size();
        }
        return pl->items[currentIndex];
    }
};