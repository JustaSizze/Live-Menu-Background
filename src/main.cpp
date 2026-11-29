#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/LevelSearchLayer.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/modify/GJGarageLayer.hpp>
#include <Geode/modify/GauntletSelectLayer.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/LevelSearchLayer.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/modify/GJGarageLayer.hpp>
#include <Geode/modify/GauntletSelectLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <emmintrin.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

using namespace geode::prelude;

static std::wstring utf8ToWide(std::string const& str) {
    if (str.empty()) return L"";
    int sizeNeeded = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    std::wstring wstr(sizeNeeded, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), wstr.data(), sizeNeeded);
    return wstr;
}

static void convertBgraToRgbaFast(const uint8_t* src, uint8_t* dst, UINT32 width) {
    UINT32 x = 0;
    const __m128i maskRB = _mm_set1_epi32(0x00FF00FF);
    const __m128i maskGA = _mm_set1_epi32(0xFF00FF00);
    const __m128i alphaMask = _mm_set1_epi32(0xFF000000);

    for (; x + 4 <= width; x += 4) {
        __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + x * 4));
        __m128i rb = _mm_and_si128(px, maskRB);
        __m128i ga = _mm_and_si128(px, maskGA);
        __m128i rShifted = _mm_srli_epi32(rb, 16);
        __m128i bShifted = _mm_slli_epi32(rb, 16);
        __m128i swapped = _mm_or_si128(_mm_or_si128(rShifted, bShifted), ga);
        swapped = _mm_or_si128(swapped, alphaMask);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x * 4), swapped);
    }

    for (; x < width; ++x) {
        dst[x * 4 + 0] = src[x * 4 + 2];
        dst[x * 4 + 1] = src[x * 4 + 1];
        dst[x * 4 + 2] = src[x * 4 + 0];
        dst[x * 4 + 3] = 255;
    }
}

class MenuVideoPlayer : public CCNode {
public:
    IMFSourceReader* m_reader = nullptr;
    CCTexture2D* m_texture = nullptr;
    CCSprite* m_sprite = nullptr;
    UINT32 m_width = 0;
    UINT32 m_height = 0;
    LONG m_stride = 0;
    double m_frameInterval = 1.0 / 60.0;

    std::vector<uint8_t> m_frontBuffer;
    std::vector<uint8_t> m_backBuffer;
    std::mutex m_frameMutex;
    std::thread m_decodeThread;
    std::atomic<bool> m_running{ false };
    std::atomic<bool> m_hasNewFrame{ false };
    std::atomic<bool> m_paused{ false };
    std::atomic<bool> m_restartRequested{ false };
    bool m_mfInitialized = false;

    static MenuVideoPlayer* create(std::wstring const& widePath) {
        auto ret = new MenuVideoPlayer();
        if (ret && ret->initWithFile(widePath)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    ~MenuVideoPlayer() override {
        this->unscheduleUpdate();
        m_running = false;
        if (m_decodeThread.joinable()) {
            m_decodeThread.join();
        }
        if (m_reader) {
            m_reader->Release();
            m_reader = nullptr;
        }
        if (m_texture) {
            m_texture->release();
            m_texture = nullptr;
        }
        if (m_mfInitialized) {
            MFShutdown();
        }
    }

    bool initWithFile(std::wstring const& widePath) {
        if (!CCNode::init()) return false;

        if (FAILED(MFStartup(MF_VERSION))) {
            return false;
        }
        m_mfInitialized = true;

        IMFAttributes* attrs = nullptr;
        if (FAILED(MFCreateAttributes(&attrs, 1))) {
            return false;
        }
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

        HRESULT hr = MFCreateSourceReaderFromURL(widePath.c_str(), attrs, &m_reader);
        attrs->Release();
        if (FAILED(hr) || !m_reader) {
            return false;
        }

        m_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        m_reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);

        IMFMediaType* outType = nullptr;
        if (FAILED(MFCreateMediaType(&outType))) return false;
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);

        hr = m_reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, outType);
        outType->Release();
        if (FAILED(hr)) {
            return false;
        }

        IMFMediaType* currentType = nullptr;
        if (FAILED(m_reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &currentType))) {
            return false;
        }

        UINT32 w = 0, h = 0;
        MFGetAttributeSize(currentType, MF_MT_FRAME_SIZE, &w, &h);

        UINT32 fpsNum = 60, fpsDen = 1;
        if (SUCCEEDED(MFGetAttributeRatio(currentType, MF_MT_FRAME_RATE, &fpsNum, &fpsDen)) && fpsNum > 0 && fpsDen > 0) {
            double fps = static_cast<double>(fpsNum) / static_cast<double>(fpsDen);
            if (fps >= 10.0 && fps <= 120.0) {
                m_frameInterval = 1.0 / fps;
            }
        }

        UINT32 defaultStride = 0;
        if (FAILED(currentType->GetUINT32(MF_MT_DEFAULT_STRIDE, &defaultStride))) {
            defaultStride = w * 4;
        }
        m_stride = static_cast<LONG>(defaultStride);
        currentType->Release();

        if (w == 0 || h == 0) return false;
        m_width = w;
        m_height = h;

        size_t bufSize = static_cast<size_t>(m_width) * m_height * 4;
        m_frontBuffer.resize(bufSize, 0);
        m_backBuffer.resize(bufSize, 0);

        if (!decodeOneFrame(m_frontBuffer)) {
            return false;
        }

        m_texture = new CCTexture2D();
        if (!m_texture->initWithData(
            m_frontBuffer.data(),
            kCCTexture2DPixelFormat_RGBA8888,
            m_width,
            m_height,
            CCSizeMake(static_cast<float>(m_width), static_cast<float>(m_height))
        )) {
            return false;
        }

        m_sprite = CCSprite::createWithTexture(m_texture);
        if (!m_sprite) return false;

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        float scaleX = winSize.width / m_sprite->getContentSize().width;
        float scaleY = winSize.height / m_sprite->getContentSize().height;
        m_sprite->setScale(std::max(scaleX, scaleY));
        m_sprite->setPosition(winSize / 2);
        this->addChild(m_sprite);

        m_running = true;
        m_decodeThread = std::thread([this]() {
            using clock = std::chrono::steady_clock;
            auto nextTick = clock::now();
            auto step = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(m_frameInterval));

            while (m_running) {
                if (m_paused) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    nextTick = clock::now();
                    continue;
                }
                if (m_restartRequested.exchange(false) && m_reader) {
                    PROPVARIANT varPos;
                    PropVariantInit(&varPos);
                    varPos.vt = VT_I8;
                    varPos.hVal.QuadPart = 0;
                    m_reader->SetCurrentPosition(GUID_NULL, varPos);
                    PropVariantClear(&varPos);
                    nextTick = clock::now();
                }
                nextTick += step;
                if (!m_hasNewFrame) {
                    if (decodeOneFrame(m_backBuffer)) {
                        std::lock_guard<std::mutex> lock(m_frameMutex);
                        m_frontBuffer.swap(m_backBuffer);
                        m_hasNewFrame = true;
                    }
                }
                auto now = clock::now();
                if (nextTick > now) {
                    std::this_thread::sleep_until(nextTick);
                }
                else {
                    nextTick = now;
                }
            }
            });

        this->scheduleUpdate();
        return true;
    }

    bool decodeOneFrame(std::vector<uint8_t>& targetBuf) {
        if (!m_reader) return false;

        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        IMFSample* sample = nullptr;

        HRESULT hr = m_reader->ReadSample(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            0,
            &streamIndex,
            &flags,
            &timestamp,
            &sample
        );

        if (FAILED(hr)) return false;

        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (sample) sample->Release();
            PROPVARIANT varPos;
            PropVariantInit(&varPos);
            varPos.vt = VT_I8;
            varPos.hVal.QuadPart = 0;
            m_reader->SetCurrentPosition(GUID_NULL, varPos);
            PropVariantClear(&varPos);

            hr = m_reader->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                0,
                &streamIndex,
                &flags,
                &timestamp,
                &sample
            );
            if (FAILED(hr) || !sample) return false;
        }

        if (!sample) return false;

        IMFMediaBuffer* buffer = nullptr;
        hr = sample->ConvertToContiguousBuffer(&buffer);
        if (SUCCEEDED(hr) && buffer) {
            BYTE* rawData = nullptr;
            DWORD maxLen = 0, curLen = 0;
            if (SUCCEEDED(buffer->Lock(&rawData, &maxLen, &curLen)) && rawData) {
                LONG absStride = std::abs(m_stride);
                bool bottomUp = (m_stride < 0);

                for (UINT32 y = 0; y < m_height; ++y) {
                    UINT32 srcY = bottomUp ? (m_height - 1 - y) : y;
                    const uint8_t* srcRow = rawData + static_cast<size_t>(srcY) * absStride;
                    uint8_t* dstRow = targetBuf.data() + static_cast<size_t>(y) * m_width * 4;
                    convertBgraToRgbaFast(srcRow, dstRow, m_width);
                }
                buffer->Unlock();
            }
            buffer->Release();
        }

        sample->Release();
        return true;
    }

    void update(float dt) override {
        if (!m_paused && !this->getParent()) {
            if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
                for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
                    if (auto* layer = typeinfo_cast<CCLayer*>(child)) {
                        if (!typeinfo_cast<PlayLayer*>(layer) && !typeinfo_cast<LevelEditorLayer*>(layer)) {
                            this->setZOrder(-10);
                            layer->addChild(this);
                            break;
                        }
                    }
                }
            }
        }
        if (m_hasNewFrame && m_texture && m_frameMutex.try_lock()) {
            glBindTexture(GL_TEXTURE_2D, m_texture->getName());
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_width, m_height, GL_RGBA, GL_UNSIGNED_BYTE, m_frontBuffer.data());
            m_hasNewFrame = false;
            m_frameMutex.unlock();
        }
    }
};

static bool isVideoFile(std::string pathStr) {
    auto dotPos = pathStr.find_last_of('.');
    if (dotPos == std::string::npos) return false;
    std::string ext = pathStr.substr(dotPos);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
        });
    return ext == ".mp4" || ext == ".mov" || ext == ".avi" || ext == ".wmv" || ext == ".mkv" || ext == ".webm";
}
static MenuVideoPlayer* g_sharedPlayer = nullptr;
static std::string g_sharedVideoPath;
static bool g_restartAfterGameplay = false;

static bool isBoolSettingEnabled(char const* key, bool fallback = true) {
    if (auto s = Mod::get()->getSetting(key)) {
        if (auto bs = geode::cast::typeinfo_cast<BoolSettingV3*>(s.get())) {
            return bs->getValue();
        }
    }
    return fallback;
}

static asp::fs::Path getFileSettingPath(char const* key) {
    if (auto setting = Mod::get()->getSetting(key)) {
        if (auto fileSetting = geode::cast::typeinfo_cast<FileSettingV3*>(setting.get())) {
            return fileSetting->getValue();
        }
    }
    return {};
}

static asp::fs::Path resolveBackgroundForLayer(CCLayer* layer) {
    if (layer) {
        asp::fs::Path overridePath;
        if (typeinfo_cast<MenuLayer*>(layer)) {
            overridePath = getFileSettingPath("menu-custom-file");
        }
        else if (typeinfo_cast<CreatorLayer*>(layer)) {
            overridePath = getFileSettingPath("creator-custom-file");
        }
        else if (typeinfo_cast<GJGarageLayer*>(layer)) {
            overridePath = getFileSettingPath("garage-custom-file");
        }
        else if (
            typeinfo_cast<LevelSearchLayer*>(layer) ||
            typeinfo_cast<LevelBrowserLayer*>(layer) ||
            typeinfo_cast<LevelInfoLayer*>(layer) ||
            typeinfo_cast<GauntletSelectLayer*>(layer)
        ) {
            overridePath = getFileSettingPath("search-custom-file");
        }

        if (!overridePath.empty() && overridePath.exists()) {
            return overridePath;
        }
    }

    std::string preset = "KOCMOC UNLEASHED";
    if (auto presetSet = Mod::get()->getSetting("bg-preset")) {
        if (auto strSet = geode::cast::typeinfo_cast<StringSettingV3*>(presetSet.get())) {
            preset = strSet->getValue();
        }
    }
    if (preset == "Default GD") return {};

    auto resDir = Mod::get()->getResourcesDir();
    if (preset == "KOCMOC UNLEASHED") return resDir / "kocmoc.mp4";
    if (preset == "GRIEF") return resDir / "grief.mp4";
    return getFileSettingPath("custom-file");
}

static void setDefaultLayerBgVisible(CCLayer* layer, bool visible) {
    if (!layer) return;
    if (auto menuLayer = typeinfo_cast<MenuLayer*>(layer)) {
        if (auto menuGameLayer = menuLayer->getChildByType<CCLayer>(0)) {
            menuGameLayer->setVisible(visible);
            if (visible) menuGameLayer->scheduleUpdate();
            else menuGameLayer->unscheduleUpdate();
        }
        return;
    }

    for (auto* child : CCArrayExt<CCNode*>(layer->getChildren())) {
        auto id = child->getID();
        if (id == "live-menu-bg-video"_spr || id == "live-menu-bg-sprite"_spr || id == "live-menu-dim-layer"_spr) continue;
        if (id == "main-menu-bg" || id == "background" || id == "bg") {
            child->setVisible(visible);
            continue;
        }
        if (auto* spr = typeinfo_cast<CCSprite*>(child)) {
            if (spr->getZOrder() < 0) {
                spr->setVisible(visible);
            }
        }
    }
}

static void clearLayerCustomBg(CCLayer* layer) {
    if (!layer) return;
    if (auto oldSprite = layer->getChildByID("live-menu-bg-sprite"_spr)) oldSprite->removeFromParent();
    if (auto oldDim = layer->getChildByID("live-menu-dim-layer"_spr)) oldDim->removeFromParent();
    if (g_sharedPlayer && g_sharedPlayer->getParent() == layer) {
        g_sharedPlayer->removeFromParentAndCleanup(false);
    }
}

static bool shouldYieldToLevelThumbnails(CCLayer* layer) {
    if (!layer || !typeinfo_cast<LevelInfoLayer*>(layer)) return false;
    if (!isBoolSettingEnabled("level-thumbnails-compat", true)) return false;
    return Loader::get()->isModLoaded("cdc.level_thumbnails");
}

static void applyMenuBackground(CCLayer* targetLayer, bool forceReload = false) {
    if (!targetLayer) return;

    if (shouldYieldToLevelThumbnails(targetLayer)) {
        clearLayerCustomBg(targetLayer);
        setDefaultLayerBgVisible(targetLayer, true);
        if (g_sharedPlayer) {
            g_sharedPlayer->m_paused = false;
        }
        return;
    }

    clearLayerCustomBg(targetLayer);

    asp::fs::Path filePath = resolveBackgroundForLayer(targetLayer);
    int dimPercent = 25;
    if (auto dimSet = Mod::get()->getSetting("dim-opacity")) {
        if (auto intSet = geode::cast::typeinfo_cast<IntSettingV3*>(dimSet.get())) {
            dimPercent = (int)intSet->getValue();
        }
    }

    if (!filePath.empty() && filePath.exists()) {
        setDefaultLayerBgVisible(targetLayer, false);
        std::string pathStr = filePath.string();
        if (isVideoFile(pathStr)) {
            if (forceReload || !g_sharedPlayer || g_sharedVideoPath != pathStr) {
                if (g_sharedPlayer) {
                    g_sharedPlayer->removeFromParent();
                    g_sharedPlayer->release();
                    g_sharedPlayer = nullptr;
                }
                g_sharedVideoPath = pathStr;
                if (auto videoNode = MenuVideoPlayer::create(utf8ToWide(pathStr))) {
                    videoNode->retain();
                    g_sharedPlayer = videoNode;
                }
            }
            if (g_sharedPlayer) {
                g_sharedPlayer->m_paused = false;
                if (g_restartAfterGameplay) {
                    g_restartAfterGameplay = false;
                    g_sharedPlayer->m_restartRequested = true;
                }
                if (g_sharedPlayer->getParent() != targetLayer) {
                    g_sharedPlayer->removeFromParentAndCleanup(false);
                    g_sharedPlayer->setZOrder(-10);
                    g_sharedPlayer->setID("live-menu-bg-video"_spr);
                    targetLayer->addChild(g_sharedPlayer);
                    g_sharedPlayer->onEnter();
                    g_sharedPlayer->scheduleUpdate();
                }
            }
        }
        else {
            if (g_sharedPlayer) {
                g_sharedPlayer->removeFromParent();
                g_sharedPlayer->release();
                g_sharedPlayer = nullptr;
                g_sharedVideoPath.clear();
            }
            auto bytesRes = file::readBinary(filePath);
            if (bytesRes.isOk()) {
                auto& bytes = bytesRes.unwrap();
                auto image = new CCImage();
                if (image->initWithImageData(bytes.data(), (int)bytes.size())) {
                    auto texture = new CCTexture2D();
                    if (texture->initWithImage(image)) {
                        if (auto bgSprite = CCSprite::createWithTexture(texture)) {
                            auto winSize = CCDirector::sharedDirector()->getWinSize();
                            float scaleX = winSize.width / bgSprite->getContentSize().width;
                            float scaleY = winSize.height / bgSprite->getContentSize().height;
                            bgSprite->setScale(std::max(scaleX, scaleY));
                            bgSprite->setPosition(winSize / 2);
                            bgSprite->setZOrder(-10);
                            bgSprite->setID("live-menu-bg-sprite"_spr);
                            targetLayer->addChild(bgSprite);
                        }
                    }
                    texture->release();
                }
                image->release();
            }
        }
        if (dimPercent > 0) {
            GLubyte alpha = (dimPercent * 255) / 100;
            auto dimLayer = CCLayerColor::create(ccc4(0, 0, 0, alpha));
            dimLayer->setZOrder(-9);
            dimLayer->setID("live-menu-dim-layer"_spr);
            targetLayer->addChild(dimLayer);
        }
    }
    else {
        if (g_sharedPlayer) {
            g_sharedPlayer->removeFromParent();
            g_sharedPlayer->release();
            g_sharedPlayer = nullptr;
            g_sharedVideoPath.clear();
        }
        setDefaultLayerBgVisible(targetLayer, true);
    }
}

static void onEnterGameplayScene() {
    if (g_sharedPlayer) {
        g_sharedPlayer->m_paused = true;
        g_sharedPlayer->removeFromParentAndCleanup(false);
    }
    g_restartAfterGameplay = true;
}

class $modify(LiveBgMenuLayer, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        applyMenuBackground(this);
        auto winSize = CCDirector::sharedDirector()->getWinSize();
        CCNode* btnSprite = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
        if (btnSprite) {
            btnSprite->setScale(0.75f);
        }
        else {
            btnSprite = ButtonSprite::create("BG", "goldFont.fnt", "GJ_button_01.png", 0.7f);
        }
        if (btnSprite) {
            auto bgBtn = CCMenuItemSpriteExtra::create(
                btnSprite,
                this,
                menu_selector(LiveBgMenuLayer::onOpenBgSettings)
            );
            bgBtn->setID("live-menu-bg-settings-btn"_spr);
auto cornerMenu = CCMenu::create();
cornerMenu->setPosition({ winSize.width - 19.f, winSize.height - 19.f });
cornerMenu->setZOrder(100);
cornerMenu->setID("live-menu-bg-corner-menu"_spr);
cornerMenu->addChild(bgBtn);
this->addChild(cornerMenu);
}
return true;
}
void onEnter() {
MenuLayer::onEnter();
applyMenuBackground(this);
}
void onOpenBgSettings(CCObject*) {
geode::openSettingsPopup(Mod::get(), false);
}
};
class $modify(LiveBgDirector, CCDirector) {
void willSwitchToScene(CCScene* scene) {
CCDirector::willSwitchToScene(scene);
if (!scene) return;
CCScene* targetScene = scene;
            if (auto* trans = typeinfo_cast<CCTransitionScene*>(scene)) {
if (auto* inScene = trans->m_pInScene) {
targetScene = inScene;
}
}
if (targetScene->getChildByType<PlayLayer>(0) || targetScene->getChildByType<LevelEditorLayer>(0)) {
onEnterGameplayScene();
return;
}
if (auto* mainMenu = targetScene->getChildByType<MenuLayer>(0)) {
applyMenuBackground(mainMenu);
return;
}
if (isBoolSettingEnabled("play-in-submenus", true)) {
if (auto* layer = targetScene->getChildByType<CCLayer>(0)) {
applyMenuBackground(layer);
}
}
else if (auto* layer = targetScene->getChildByType<CCLayer>(0)) {
clearLayerCustomBg(layer);
setDefaultLayerBgVisible(layer, true);
}
}
};
class $modify(PlayLayer) {
bool init(GJGameLevel* level, bool useReplay) {
onEnterGameplayScene();
return PlayLayer::init(level, useReplay);
}
};
class $modify(LevelEditorLayer) {
bool init(GJGameLevel* level, bool noUI) {
onEnterGameplayScene();
return LevelEditorLayer::init(level, noUI);
}
};
$execute {
geode::listenForAllSettingChanges([](std::string_view key, std::shared_ptr<geode::SettingV3>) {
if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
if (auto* mainMenu = scene->getChildByType<MenuLayer>(0)) {
applyMenuBackground(mainMenu, true);
}
else if (auto* layer = scene->getChildByType<CCLayer>(0)) {
if (isBoolSettingEnabled("play-in-submenus", true)) {
applyMenuBackground(layer, true);
}
else {
clearLayerCustomBg(layer);
setDefaultLayerBgVisible(layer, true);
}
}
}
});
}
