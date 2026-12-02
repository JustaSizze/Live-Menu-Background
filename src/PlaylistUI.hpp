#pragma once
#include "Playlists.hpp"
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#ifdef GEODE_IS_WINDOWS
#include <commdlg.h>
#else
#include <Geode/utils/file.hpp>
#endif
#include <functional>

using namespace geode::prelude;

static std::function<void()> g_onPlaylistSelectionChanged = nullptr;

#ifdef GEODE_IS_WINDOWS
static std::string openVideoFileDialog() {
    wchar_t fileBuf[MAX_PATH] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"Video / GIF Files\0*.mp4;*.webm;*.gif;*.mov;*.mkv;*.avi;*.wmv\0All Files\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return geode::utils::string::wideToUtf8(fileBuf);
    return "";
}
#endif

static std::string getDisplayTitleForSource(std::string const& src) {
    if (src.find("youtube.com") != std::string::npos || src.find("youtu.be") != std::string::npos) return "YouTube: " + src;
    if (src.find("http://") == 0 || src.find("https://") == 0) return "URL: " + src;
    auto path = std::filesystem::path(geode::utils::string::utf8ToWide(src));
    auto name = geode::utils::string::wideToUtf8(path.filename().wstring());
    return name.empty() ? src : name;
}

class TextPromptPopup : public geode::Popup {
protected:
    geode::TextInput* m_input = nullptr;
    std::function<void(std::string const&)> m_callback;
    bool init(std::string const& title, std::string const& placeholder, std::string const& initial, std::string const& btnText, std::function<void(std::string const&)> cb) {
        if (!Popup::init(340.f, 165.f)) return false;
        m_callback = std::move(cb);
        this->setTitle(title);
        m_input = geode::TextInput::create(280.f, placeholder);
        m_input->setString(initial);
        m_input->setPosition({m_mainLayer->getContentSize().width / 2.f, 92.f});
        m_mainLayer->addChild(m_input);
        auto okBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create(btnText.c_str(), "goldFont.fnt", "GJ_button_01.png", 0.8f), this, menu_selector(TextPromptPopup::onConfirm));
        auto menu = CCMenu::createWithItem(okBtn);
        menu->setPosition({m_mainLayer->getContentSize().width / 2.f, 38.f});
        m_mainLayer->addChild(menu);
        return true;
    }
    void onConfirm(CCObject*) {
        if (m_callback) m_callback(m_input ? m_input->getString() : "");
        this->onClose(nullptr);
    }
public:
    static TextPromptPopup* create(std::string const& title, std::string const& placeholder, std::string const& initial, std::string const& btnText, std::function<void(std::string const&)> cb) {
        auto ret = new TextPromptPopup();
        if (ret && ret->init(title, placeholder, initial, btnText, std::move(cb))) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret); return nullptr;
    }
};
class PlaylistEditorPopup : public geode::Popup {
protected:
    std::string m_playlistId;
    geode::ScrollLayer* m_scroll = nullptr;
    CCMenuItemSpriteExtra* m_modeBtn = nullptr;
    std::vector<CCNode*> m_rowNodes;
    int m_dragIndex = -1;
    float m_dragStartY = 0.f, m_dragOrigNodeY = 0.f, m_rowPitch = 40.f;

    PlaylistData* getPl() { return PlaylistStore::get().findById(m_playlistId); }

    CCNode* createModeIcon(bool shuffle) {
        auto holder = CCNode::create(); holder->setContentSize({34.f, 34.f});
        if (auto bg = cocos2d::extension::CCScale9Sprite::create("GJ_button_04.png")) { bg->setContentSize({34.f, 34.f}); bg->setPosition({17.f, 17.f}); holder->addChild(bg); }
        if (!shuffle) {
            if (auto arr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png")) { arr->setFlipX(true); arr->setScale(0.55f); arr->setPosition({17.f, 17.f}); holder->addChild(arr); }
        } else {
            auto a1 = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
            auto a2 = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
            if (a1 && a2) {
                a1->setFlipX(true); a1->setRotation(-32.f); a1->setScale(0.42f); a1->setPosition({16.f, 20.f});
                a2->setFlipX(true); a2->setRotation(32.f); a2->setScale(0.42f); a2->setPosition({18.f, 13.f});
                holder->addChild(a1); holder->addChild(a2);
            }
        }
        return holder;
    }

    CCNode* createDragHandleIcon() {
        auto holder = CCNode::create(); holder->setContentSize({28.f, 28.f});
        auto up = CCSprite::createWithSpriteFrameName("edit_upBtn_001.png");
        auto dn = CCSprite::createWithSpriteFrameName("edit_downBtn_001.png");
        if (!up) up = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
        if (!dn) dn = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
        if (up) { if (up->getContentSize().width > 35.f) up->setRotation(90.f); up->setScale(0.55f); up->setPosition({10.f, 18.f}); holder->addChild(up); }
        if (dn) { if (dn->getContentSize().width > 35.f) dn->setRotation(-90.f); dn->setScale(0.55f); dn->setPosition({18.f, 10.f}); holder->addChild(dn); }
        return holder;
    }

    bool init(std::string const& playlistId) {
        auto winSize = CCDirector::sharedDirector()->getWinSize();
        if (!Popup::init(winSize.width - 28.f, winSize.height - 22.f)) return false;
        m_playlistId = playlistId;
        auto* pl = getPl();
        this->setTitle(pl ? pl->name : "Playlist");
        auto size = m_mainLayer->getContentSize();
        m_modeBtn = CCMenuItemSpriteExtra::create(createModeIcon(pl ? pl->shuffle : false), this, menu_selector(PlaylistEditorPopup::onToggleMode));
        auto topMenu = CCMenu::createWithItem(m_modeBtn); topMenu->setPosition({size.width - 34.f, size.height - 24.f}); m_mainLayer->addChild(topMenu, 5);
        float listW = size.width - 40.f, listH = size.height - 96.f;
        auto listBg = cocos2d::extension::CCScale9Sprite::create("square02b_001.png");
        listBg->setColor({0, 0, 0}); listBg->setOpacity(95); listBg->setContentSize({listW, listH}); listBg->setPosition({size.width / 2.f, size.height / 2.f + 4.f}); m_mainLayer->addChild(listBg);
        m_scroll = geode::ScrollLayer::create({listW, listH});
        m_scroll->ignoreAnchorPointForPosition(false); m_scroll->setAnchorPoint({0.5f, 0.5f}); m_scroll->setPosition({size.width / 2.f, size.height / 2.f + 4.f}); m_mainLayer->addChild(m_scroll, 2);
        auto addFileBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("+ Add File", "goldFont.fnt", "GJ_button_01.png", 0.75f), this, menu_selector(PlaylistEditorPopup::onAddFile));
        auto addUrlBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("+ Add YouTube / URL", "goldFont.fnt", "GJ_button_02.png", 0.75f), this, menu_selector(PlaylistEditorPopup::onAddUrl));
        auto bottomMenu = CCMenu::create(); bottomMenu->addChild(addFileBtn); bottomMenu->addChild(addUrlBtn); bottomMenu->alignItemsHorizontallyWithPadding(16.f); bottomMenu->setPosition({size.width / 2.f, 26.f}); m_mainLayer->addChild(bottomMenu, 5);
        this->setTouchEnabled(true); refreshList(); return true;
    }

    void onToggleMode(CCObject*) {
        auto* pl = getPl(); if (!pl) return;
        pl->shuffle = !pl->shuffle; PlaylistStore::get().save();
        if (m_modeBtn) m_modeBtn->setNormalImage(createModeIcon(pl->shuffle));
        FLAlertLayer::create("Playback Order", pl->shuffle ? "Mode: <cy>Shuffle</c> (random order)" : "Mode: <cg>Sequential</c> (in order)", "OK")->show();
    }

    void onAddFile(CCObject*) {
#ifdef GEODE_IS_WINDOWS
        auto path = openVideoFileDialog(); if (path.empty()) return;
        auto* pl = getPl(); if (!pl) return;
        if (std::find(pl->items.begin(), pl->items.end(), path) != pl->items.end()) { FLAlertLayer::create("Duplicate", "This video is already in this playlist!", "OK")->show(); return; }
        pl->items.push_back(path); PlaylistStore::get().save(); refreshList();
        if (PlaylistStore::get().activeId == m_playlistId && g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
#else
        auto plId = m_playlistId;
        geode::Ref<PlaylistEditorPopup> self = this;
        geode::utils::file::pick(
            geode::utils::file::PickMode::OpenFile,
            geode::utils::file::FilePickOptions{}
        ).listen([self, plId](geode::Result<std::filesystem::path>* res) {
            if (!res || !res->isOk()) return;
            auto path = geode::utils::string::pathToString(res->unwrap());
            if (path.empty()) return;
            auto* pl = PlaylistStore::get().findById(plId);
            if (!pl) return;
            if (std::find(pl->items.begin(), pl->items.end(), path) != pl->items.end()) {
                FLAlertLayer::create("Duplicate", "This video is already in this playlist!", "OK")->show();
                return;
            }
            pl->items.push_back(path);
            PlaylistStore::get().save();
            if (self) self->refreshList();
            if (PlaylistStore::get().activeId == plId && g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
        });
#endif
    }

    void onAddUrl(CCObject*) {
        auto plId = m_playlistId;
        TextPromptPopup::create("Add YouTube / Stream URL", "https://youtube.com...", "", "Add", [this, plId](std::string const& url) {
            if (url.empty()) return;
            auto* pl = PlaylistStore::get().findById(plId); if (!pl) return;
            if (std::find(pl->items.begin(), pl->items.end(), url) != pl->items.end()) { FLAlertLayer::create("Duplicate", "This video is already in this playlist!", "OK")->show(); return; } pl->items.push_back(url); PlaylistStore::get().save(); this->refreshList();
            if (PlaylistStore::get().activeId == plId && g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
        })->show();
    }

    void onDeleteItem(CCObject* sender) {
        int idx = sender->getTag(); auto* pl = getPl();
        if (!pl || idx < 0 || idx >= (int)(pl->items.size())) return;
        pl->items.erase(pl->items.begin() + idx); PlaylistStore::get().save(); refreshList();
        if (PlaylistStore::get().activeId == m_playlistId && g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
    }
    void refreshList() {
        if (!m_scroll) return;
        auto content = m_scroll->m_contentLayer; content->removeAllChildren(); m_rowNodes.clear();
        m_mainLayer->removeChildByTag(777);
        auto* pl = getPl(); float width = m_scroll->getContentSize().width, minH = m_scroll->getContentSize().height;
        if (!pl || pl->items.empty()) {
            content->setContentSize({width, minH}); content->setPosition({0.f, 0.f});
            auto size = m_mainLayer->getContentSize();
            auto lbl = CCLabelBMFont::create("No videos yet. Add a file or YouTube link below!", "bigFont.fnt");
            lbl->limitLabelWidth(width - 28.f, 0.42f, 0.1f); lbl->setOpacity(175); lbl->setTag(777);
            lbl->setPosition({size.width / 2.f, size.height / 2.f + 4.f});
            m_mainLayer->addChild(lbl, 4); return;
        }
        int count = (int)(pl->items.size());
        float totalH = std::max(minH, count * m_rowPitch + 10.f);
        content->setAnchorPoint({0.f, 0.f}); content->setContentSize({width, totalH}); content->setPosition({0.f, minH - totalH});
        bool showDrag = count > 2;
        for (int i = 0; i < count; ++i) {
            float y = totalH - 24.f - i * m_rowPitch;
            auto row = CCNode::create(); row->setAnchorPoint({0.5f, 0.5f}); row->setContentSize({width - 14.f, 34.f}); row->setPosition({width / 2.f, y});
            auto card = cocos2d::extension::CCScale9Sprite::create("square02b_001.png");
            card->setColor({35, 42, 62}); card->setOpacity(245); card->setContentSize(row->getContentSize()); card->setPosition(row->getContentSize() / 2.f);
            row->addChild(card);
            std::string title = std::to_string(i + 1) + ". " + getDisplayTitleForSource(pl->items[i]);
            if (title.size() > 54) title = title.substr(0, 51) + "...";
            auto lbl = CCLabelBMFont::create(title.c_str(), "chatFont.fnt");
            lbl->setAnchorPoint({0.f, 0.5f}); lbl->setScale(0.85f); lbl->setPosition({12.f, 17.f});
            row->addChild(lbl);
            auto rowMenu = CCMenu::create(); rowMenu->setPosition({0.f, 0.f}); row->addChild(rowMenu);
            if (auto delSpr = CCSprite::createWithSpriteFrameName("GJ_trashBtn_001.png")) {
                delSpr->setScale(0.55f);
                auto delBtn = CCMenuItemSpriteExtra::create(delSpr, this, menu_selector(PlaylistEditorPopup::onDeleteItem));
                delBtn->setTag(i); delBtn->setPosition({row->getContentSize().width - (showDrag ? 52.f : 22.f), 17.f});
                rowMenu->addChild(delBtn);
            }
            if (showDrag) {
                auto handle = createDragHandleIcon(); handle->setTag(900 + i); handle->setPosition({row->getContentSize().width - 32.f, 3.f});
                row->addChild(handle, 3);
            }
            content->addChild(row, 1); m_rowNodes.push_back(row);
        }
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        auto* pl = getPl();
        if (pl && pl->items.size() > 2 && m_scroll) {
            auto ptInContent = m_scroll->m_contentLayer->convertTouchToNodeSpace(touch);
            int nRows = (int)(m_rowNodes.size());
            for (int i = 0; i < nRows; ++i) {
                auto* row = m_rowNodes[i];
                float rightEdge = row->getPositionX() + row->getContentSize().width / 2.f;
                if (ptInContent.x >= rightEdge - 42.f && ptInContent.x <= rightEdge + 6.f && std::abs(ptInContent.y - row->getPositionY()) <= row->getContentSize().height / 2.f + 3.f) {
                    m_dragIndex = i; m_dragStartY = ptInContent.y; m_dragOrigNodeY = row->getPositionY(); m_scroll->setTouchEnabled(false);
                    row->setZOrder(50); row->stopAllActions(); row->runAction(CCScaleTo::create(0.08f, 1.05f));
                    return true;
                }
            }
        }
        return Popup::ccTouchBegan(touch, event);
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* event) override {
        int nRows = (int)(m_rowNodes.size());
        if (m_dragIndex >= 0 && m_dragIndex < nRows) {
            auto* pl = getPl(); if (!pl) return;
            auto ptInContent = m_scroll->m_contentLayer->convertTouchToNodeSpace(touch);
            auto* dragged = m_rowNodes[m_dragIndex];
            dragged->setPositionY(m_dragOrigNodeY + (ptInContent.y - m_dragStartY));
            float totalH = m_scroll->m_contentLayer->getContentSize().height;
            int targetIdx = std::max(0, std::min((int)(std::round((totalH - 24.f - dragged->getPositionY()) / m_rowPitch)), nRows - 1));
            if (targetIdx != m_dragIndex) {
                std::swap(pl->items[m_dragIndex], pl->items[targetIdx]); std::swap(m_rowNodes[m_dragIndex], m_rowNodes[targetIdx]);
                m_dragIndex = targetIdx;
                for (int i = 0; i < nRows; ++i) if (i != m_dragIndex) m_rowNodes[i]->setPositionY(totalH - 24.f - i * m_rowPitch);
            }
            return;
        }
        Popup::ccTouchMoved(touch, event);
    }

    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (m_dragIndex >= 0) { if (m_scroll) m_scroll->setTouchEnabled(true);
            m_dragIndex = -1; PlaylistStore::get().save(); refreshList();
            if (PlaylistStore::get().activeId == m_playlistId && g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
            return;
        }
        Popup::ccTouchEnded(touch, event);
    }

public:
    static PlaylistEditorPopup* create(std::string const& playlistId) {
        auto ret = new PlaylistEditorPopup();
        if (ret && ret->init(playlistId)) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret); return nullptr;
    }
};
class PlaylistsManagerPopup : public geode::Popup {
protected:
    geode::ScrollLayer* m_scroll = nullptr;

    bool init() {
        if (!Popup::init(410.f, 275.f)) return false;
        this->setTitle("Playlists");
        auto size = m_mainLayer->getContentSize();
        float listW = 366.f, listH = 175.f;
        auto listBg = cocos2d::extension::CCScale9Sprite::create("square02b_001.png");
        listBg->setColor({0, 0, 0}); listBg->setOpacity(95); listBg->setContentSize({listW, listH}); listBg->setPosition({size.width / 2.f, size.height / 2.f + 6.f}); m_mainLayer->addChild(listBg);
        m_scroll = geode::ScrollLayer::create({listW, listH});
        m_scroll->ignoreAnchorPointForPosition(false); m_scroll->setAnchorPoint({0.5f, 0.5f}); m_scroll->setPosition({size.width / 2.f, size.height / 2.f + 6.f}); m_mainLayer->addChild(m_scroll, 2);
        auto createBtn = CCMenuItemSpriteExtra::create(ButtonSprite::create("Create a playlist", "goldFont.fnt", "GJ_button_01.png", 0.8f), this, menu_selector(PlaylistsManagerPopup::onCreatePlaylist));
        auto menu = CCMenu::createWithItem(createBtn); menu->setPosition({size.width / 2.f, 28.f}); m_mainLayer->addChild(menu, 5);
        refreshList(); return true;
    }

    void onCreatePlaylist(CCObject*) {
        PlaylistStore::get().createPlaylist(); refreshList();
        FLAlertLayer::create("Playlists", "Playlist created! =)", "OK")->show();
    }

    void onSelectPlaylist(CCObject* sender) {
        int idx = sender->getTag(); auto& store = PlaylistStore::get();
        if (idx < 0 || idx >= (int)(store.playlists.size())) return;
        auto& pl = store.playlists[idx];
        if (store.activeId == pl.id) { store.activeId.clear(); store.save(); refreshList(); if (g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged(); }
        else { store.activeId = pl.id; store.currentIndex = (pl.shuffle && pl.items.size() > 1) ? (size_t)(rand() % pl.items.size()) : 0; store.save(); refreshList(); if (g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged(); FLAlertLayer::create("Playlists", "Playlist selected", "OK")->show(); }
    }

    void onOpenPlaylist(CCObject* sender) {
        int idx = sender->getTag(); auto& store = PlaylistStore::get();
        if (idx < 0 || idx >= (int)(store.playlists.size())) return;
        PlaylistEditorPopup::create(store.playlists[idx].id)->show();
    }

    void onRenamePlaylist(CCObject* sender) {
        int idx = sender->getTag(); auto& store = PlaylistStore::get();
        if (idx < 0 || idx >= (int)(store.playlists.size())) return;
        std::string plId = store.playlists[idx].id, curName = store.playlists[idx].name;
        TextPromptPopup::create("Rename Playlist", "Playlist name...", curName, "Save", [this, plId](std::string const& newName) {
            if (newName.empty()) return;
            if (auto* pl = PlaylistStore::get().findById(plId)) { pl->name = newName; PlaylistStore::get().save(); this->refreshList(); }
        })->show();
    }

    void onDeletePlaylist(CCObject* sender) {
        int idx = sender->getTag(); auto& store = PlaylistStore::get();
        if (idx < 0 || idx >= (int)(store.playlists.size())) return;
        bool wasActive = (store.activeId == store.playlists[idx].id);
        store.playlists.erase(store.playlists.begin() + idx);
        if (wasActive) store.activeId.clear();
        store.save(); refreshList();
        if (wasActive && g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
    }

    void refreshList() {
        if (!m_scroll) return;
        auto content = m_scroll->m_contentLayer; content->removeAllChildren();
        m_mainLayer->removeChildByTag(777);
        auto& store = PlaylistStore::get(); float width = m_scroll->getContentSize().width, minH = m_scroll->getContentSize().height;
        if (store.playlists.empty()) {
            content->setContentSize({width, minH}); content->setPosition({0.f, 0.f});
            auto size = m_mainLayer->getContentSize();
            auto lbl = CCLabelBMFont::create("No playlists yet. Click Create a playlist below!", "bigFont.fnt");
            lbl->limitLabelWidth(width - 28.f, 0.38f, 0.1f); lbl->setOpacity(175); lbl->setTag(777);
            lbl->setPosition({size.width / 2.f, size.height / 2.f + 6.f});
            m_mainLayer->addChild(lbl, 4); return;
        }
        float pitch = 56.f; int count = (int)(store.playlists.size());
        float totalH = std::max(minH, count * pitch + 10.f);
        content->setAnchorPoint({0.f, 0.f}); content->setContentSize({width, totalH}); content->setPosition({0.f, minH - totalH});
        for (int i = 0; i < count; ++i) {
            auto const& pl = store.playlists[i]; bool isSelected = (store.activeId == pl.id);
            float y = totalH - 32.f - i * pitch;
            auto cardSize = CCSize{width - 16.f, 48.f};
            auto cardSpr = cocos2d::extension::CCScale9Sprite::create("square02b_001.png");
            cardSpr->setColor(isSelected ? ccColor3B{35, 75, 48} : ccColor3B{38, 45, 68});
            cardSpr->setOpacity(255); cardSpr->setAnchorPoint({0.5f, 0.5f}); cardSpr->setContentSize(cardSize);
            auto cardBtn = CCMenuItemSpriteExtra::create(cardSpr, this, menu_selector(PlaylistsManagerPopup::onOpenPlaylist));
            cardBtn->setTag(i); cardBtn->setPosition({width / 2.f, y});
            auto cardMenu = CCMenu::create(); cardMenu->setPosition({0.f, 0.f}); cardMenu->addChild(cardBtn); content->addChild(cardMenu, 1); auto menu = CCMenu::create(); menu->setPosition({0.f, 0.f}); content->addChild(menu, 10);
            float leftX = (width - cardSize.width) / 2.f, rightX = leftX + cardSize.width, topY = y + cardSize.height / 2.f;
            auto nameLbl = CCLabelBMFont::create(pl.name.c_str(), "goldFont.fnt");
            nameLbl->setAnchorPoint({0.f, 0.5f}); nameLbl->setScale(0.65f); nameLbl->setPosition({leftX + 12.f, y + 8.f}); content->addChild(nameLbl, 2);
            std::string sub = std::to_string(pl.items.size()) + " video(s)  |  " + (pl.shuffle ? "Shuffle" : "Sequential");
            auto subLbl = CCLabelBMFont::create(sub.c_str(), "chatFont.fnt");
            subLbl->setAnchorPoint({0.f, 0.5f}); subLbl->setScale(0.72f); subLbl->setOpacity(190); subLbl->setPosition({leftX + 12.f, y - 10.f}); content->addChild(subLbl, 2);
            float editX = leftX + 12.f + nameLbl->getContentSize().width * 0.65f + 16.f;
            auto editSpr = CCSprite::createWithSpriteFrameName("GJ_editBtn_001.png");
            if (!editSpr) editSpr = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
            if (editSpr) {
                editSpr->setScale(0.42f);
                auto editBtn = CCMenuItemSpriteExtra::create(editSpr, this, menu_selector(PlaylistsManagerPopup::onRenamePlaylist));
                editBtn->setTag(i); editBtn->setPosition({std::min(editX, rightX - 65.f), y + 8.f}); menu->addChild(editBtn, 3);
            }
            if (auto chkSpr = CCSprite::createWithSpriteFrameName(isSelected ? "GJ_checkOn_001.png" : "GJ_checkOff_001.png")) {
                chkSpr->setScale(0.58f);
                auto chkBtn = CCMenuItemSpriteExtra::create(chkSpr, this, menu_selector(PlaylistsManagerPopup::onSelectPlaylist));
                chkBtn->setTag(i); chkBtn->setPosition({rightX - 18.f, topY - 14.f}); menu->addChild(chkBtn, 4);
            }
            if (auto delSpr = CCSprite::createWithSpriteFrameName("GJ_trashBtn_001.png")) {
                delSpr->setScale(0.45f);
                auto delBtn = CCMenuItemSpriteExtra::create(delSpr, this, menu_selector(PlaylistsManagerPopup::onDeletePlaylist));
                delBtn->setTag(i); delBtn->setPosition({rightX - 18.f, y - 12.f}); menu->addChild(delBtn, 4);
            }
        }
    }

public:
    static PlaylistsManagerPopup* create() {
        auto ret = new PlaylistsManagerPopup();
        if (ret && ret->init()) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret); return nullptr;
    }
};