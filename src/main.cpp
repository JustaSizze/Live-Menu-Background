#include <Geode/modify/CCLayer.hpp>
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/Geode.hpp>
#include "PlaylistUI.hpp"
#include "AndroidVideoPlayer.hpp"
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

#ifdef GEODE_IS_WINDOWS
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

#include <Geode/utils/web.hpp>
#include <shellapi.h>
#include <cstdio>
#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "shell32.lib")
#endif

#ifdef GEODE_IS_WINDOWS
static asp::fs::Path getYtDlpPath() {
    return Mod::get()->getConfigDir() / "yt-dlp.exe";
}

static bool hasYtDlp() {
    auto p = getYtDlpPath();
    if (!p.exists()) return false;
    auto w = geode::utils::string::utf8ToWide(p.string());
    std::error_code ec;
    auto sz = std::filesystem::file_size(std::filesystem::path(w), ec);
    return !ec && sz > 10000000;
}
static std::atomic<bool> g_downloadingYtDlp{ false };
static bool g_ytDlpPromptOpen = false;
static std::mutex g_urlCacheMutex;
static std::string g_cachedYtUrl;
static std::string g_cachedDirectStream;
static std::atomic<bool> g_resolvingUrl{ false };

static bool isHttpUrl(std::string const& s) {
    return s.find("http://") == 0 || s.find("https://") == 0;
}

static bool isYouTubeUrl(std::string const& s) {
    return s.find("youtube.com") != std::string::npos || s.find("youtu.be") != std::string::npos;
}

static void promptDownloadYtDlp() {
    if (g_downloadingYtDlp) return;
    Loader::get()->queueInMainThread([]() {
        auto popup = geode::createQuickPopup(
            "YouTube Helper Required",
            "To stream YouTube videos without downloading them, <cy>yt-dlp.exe</c> is needed.\nDownload it automatically now?",
            "Cancel", "Download",
            [](FLAlertLayer*, bool btn2) {
                if (!btn2 || g_downloadingYtDlp) return;
                g_downloadingYtDlp = true;
                auto info = FLAlertLayer::create("Downloading", "Downloading yt-dlp.exe in background... Please wait ~5-15 seconds.", "OK");
                info->setZOrder(1050);
                info->show();
                std::thread([]() {
                    auto targetPath = std::filesystem::path(geode::utils::string::utf8ToWide(getYtDlpPath().string()));
                    std::filesystem::create_directories(targetPath.parent_path());
                    std::wstring destW = targetPath.wstring();
                    SetEnvironmentVariableW(L"YTDLP_OUT", destW.c_str());
                    std::wstring cmdW = L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"$ProgressPreference='SilentlyContinue';[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;Invoke-WebRequest -UseBasicParsing -Uri https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe -OutFile $env:YTDLP_OUT\"";
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    si.dwFlags = STARTF_USESHOWWINDOW;
                    si.wShowWindow = SW_HIDE;
                    PROCESS_INFORMATION pi{};
                    std::vector<wchar_t> buf(cmdW.begin(), cmdW.end());
                    buf.push_back(L'\0');
                    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
                    if (ok) {
                        WaitForSingleObject(pi.hProcess, 120000);
                        CloseHandle(pi.hProcess);
                        CloseHandle(pi.hThread);
                    }
                    bool saved = hasYtDlp();
                    Loader::get()->queueInMainThread([saved]() {
                        g_downloadingYtDlp = false;
                        if (saved) {
                            FLAlertLayer::create("Success!", "yt-dlp.exe is installed! You can now paste YouTube URLs.", "OK")->show();
                        }
                        else {
                            FLAlertLayer::create("Download Failed", "Could not download yt-dlp.exe. Check your internet connection.", "OK")->show();
                        }
                    });
                }).detach();
            },
            false
        );
        if (popup) {
            popup->setZOrder(1050);
            popup->show();
        }
    });
}
static std::string runYtDlpResolve(std::string const& ytUrl) {
    std::wstring exeW = geode::utils::string::utf8ToWide(getYtDlpPath().string());
    std::wstring urlW = geode::utils::string::utf8ToWide(ytUrl);
    std::wstring cmdLine = L"\"" + exeW + L"\" -g --no-warnings --no-playlist --extractor-args \"youtube:player_client=android\" -f \"bestvideo[ext=mp4][vcodec^=avc1][height<=1080]/bestvideo[ext=mp4][vcodec^=avc1]/best[ext=mp4]\" \"" + urlW + L"\"";

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return {};
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    BOOL ok = CreateProcessW(
        exeW.c_str(),
        cmdBuf.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi
    );
    CloseHandle(hWrite);
    if (!ok) { DWORD err = GetLastError(); CloseHandle(hRead); return "CreateProcess err=" + std::to_string(err) + " path=" + getYtDlpPath().string(); }

    std::string out;
    char buf[1024];
    DWORD bytesRead = 0;
    while (ReadFile(hRead, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
        buf[bytesRead] = '\0';
        out += buf;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);

    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) {
        out.pop_back();
    }
    auto nl = out.find('\n');
    if (nl != std::string::npos) out = out.substr(0, nl);
    return out;
}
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

#endif

static void checkAndAttachPlaylistsBtn();
#ifdef GEODE_IS_WINDOWS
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
        m_sprite->setScale(std::max(scaleX, scaleY) * 1.14f);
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
        checkAndAttachPlaylistsBtn();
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

#endif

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


static std::string getStringSettingVal(char const* key) {
    if (auto s = Mod::get()->getSetting(key)) {
        if (auto ss = geode::cast::typeinfo_cast<StringSettingV3*>(s.get())) {
            return ss->getValue();
        }
    }
    return {};
}

static bool g_ignoreSettingLock = false;

static bool enforceMutualSlotLock(std::string_view changedKey) {
    if (g_ignoreSettingLock) return false;
    static const std::pair<const char*, const char*> pairs[] = {
        {"custom-file", "custom-url"},
        {"menu-custom-file", "menu-custom-url"},
        {"creator-custom-file", "creator-custom-url"},
        {"search-custom-file", "search-custom-url"},
        {"garage-custom-file", "garage-custom-url"}
    };

    for (auto const& [fileKey, urlKey] : pairs) {
        if (changedKey == fileKey) {
            auto fPath = getFileSettingPath(fileKey);
            auto uVal = getStringSettingVal(urlKey);
            if (!fPath.empty() && !uVal.empty()) {
                g_ignoreSettingLock = true;
                if (auto s = Mod::get()->getSetting(fileKey)) {
                    if (auto fs = geode::cast::typeinfo_cast<FileSettingV3*>(s.get())) {
                        fs->setValue({});
                    }
                }
                g_ignoreSettingLock = false;
                FLAlertLayer::create("Error!", "Clear the other video slot first.", "OK")->show();
                return true;
            }
        }
        else if (changedKey == urlKey) {
            auto fPath = getFileSettingPath(fileKey);
            auto uVal = getStringSettingVal(urlKey);
            if (!uVal.empty() && !fPath.empty()) {
                g_ignoreSettingLock = true;
                if (auto s = Mod::get()->getSetting(urlKey)) {
                    if (auto ss = geode::cast::typeinfo_cast<StringSettingV3*>(s.get())) {
                        ss->setValue("");
                    }
                }
                g_ignoreSettingLock = false;
                FLAlertLayer::create("Error!", "Clear the other video slot first.", "OK")->show();
                return true;
            }
            if (!uVal.empty() && isYouTubeUrl(uVal) && !hasYtDlp()) {
                g_ignoreSettingLock = true;
                if (auto s = Mod::get()->getSetting(urlKey)) {
                    if (auto ss = geode::cast::typeinfo_cast<StringSettingV3*>(s.get())) {
                        ss->setValue("");
                    }
                }
                g_ignoreSettingLock = false;
                promptDownloadYtDlp();
                return true;
            }
        }
    }
    return false;
}

static std::string resolveMediaSourceForLayer(CCLayer* layer, bool& outIsUrl) {
    if (auto* activePl = PlaylistStore::get().getActive()) {
        auto plSrc = PlaylistStore::get().getCurrentOrFirstSource();
        if (!plSrc.empty()) {
            outIsUrl = (plSrc.find("http://") == 0 || plSrc.find("https://") == 0);
            return plSrc;
        }
    }
    outIsUrl = false;
    const char* fileKey = nullptr;
    const char* urlKey = nullptr;

    if (layer) {
        if (typeinfo_cast<MenuLayer*>(layer)) {
            fileKey = "menu-custom-file";
            urlKey = "menu-custom-url";
        }
        else if (typeinfo_cast<CreatorLayer*>(layer)) {
            fileKey = "creator-custom-file";
            urlKey = "creator-custom-url";
        }
        else if (typeinfo_cast<GJGarageLayer*>(layer)) {
            fileKey = "garage-custom-file";
            urlKey = "garage-custom-url";
        }
        else if (
            typeinfo_cast<LevelSearchLayer*>(layer) ||
            typeinfo_cast<LevelBrowserLayer*>(layer) ||
            typeinfo_cast<LevelInfoLayer*>(layer) ||
            typeinfo_cast<GauntletSelectLayer*>(layer)
        ) {
            fileKey = "search-custom-file";
            urlKey = "search-custom-url";
        }
    }

    if (urlKey) {
        auto u = getStringSettingVal(urlKey);
        if (!u.empty() && isHttpUrl(u)) {
            outIsUrl = true;
            return u;
        }
    }
    if (fileKey) {
        auto f = getFileSettingPath(fileKey);
        if (!f.empty() && f.exists()) {
            return f.string();
        }
    }

    std::string preset = getStringSettingVal("bg-preset");
    if (preset.empty()) preset = "KOCMOC UNLEASHED";
    if (preset == "Default GD") return {};

    auto resDir = Mod::get()->getResourcesDir();
    if (preset == "KOCMOC UNLEASHED") return (resDir / "kocmoc.mp4").string();
    if (preset == "GRIEF") return (resDir / "grief.mp4").string();

    auto mainUrl = getStringSettingVal("custom-url");
    if (!mainUrl.empty() && isHttpUrl(mainUrl)) {
        outIsUrl = true;
        return mainUrl;
    }
    auto mainFile = getFileSettingPath("custom-file");
    if (!mainFile.empty() && mainFile.exists()) {
        return mainFile.string();
    }
    return {};
}
static void startPlayerWithStreamOrFile(CCLayer* targetLayer, std::string const& streamOrPath, std::string const& sourceKey, bool forceReload) {
    if (!targetLayer) return;
    if (forceReload || !g_sharedPlayer || g_sharedVideoPath != sourceKey) {
        if (g_sharedPlayer) {
            g_sharedPlayer->removeFromParent();
            g_sharedPlayer->release();
            g_sharedPlayer = nullptr;
        }
        g_sharedVideoPath = sourceKey;
        #ifdef GEODE_IS_WINDOWS
        auto videoNode = MenuVideoPlayer::create(utf8ToWide(streamOrPath));
#else
        auto videoNode = MenuVideoPlayer::create(streamOrPath);
#endif
        if (videoNode) {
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

static void setDefaultLayerBgVisible(CCLayer* layer, bool visible) {
    if (!layer) return;
    if (auto menuLayer = typeinfo_cast<MenuLayer*>(layer)) {
        if (auto menuGameLayer = menuLayer->getChildByType(0)) {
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

static void showYouTubeLoadingOverlay() {
    auto scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    auto* mainMenu = scene->getChildByType<MenuLayer>(0);
    if (!mainMenu) return;
    mainMenu->removeChildByID("live-bg-yt-loading");

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    auto lbl = CCLabelBMFont::create("Loading.", "bigFont.fnt");
    if (!lbl) return;
    lbl->setID("live-bg-yt-loading");
    lbl->setAnchorPoint({0.f, 1.f});
    lbl->setScale(0.42f);
    lbl->setPosition({34.f, winSize.height - 6.f});
    lbl->setOpacity(240);
    mainMenu->addChild(lbl, 5);

    auto actions = CCArray::create();
    for (int step = 1; step <= 10; ++step) {
        int dots = (step % 3) + 1;
        actions->addObject(CCDelayTime::create(0.45f));
        if (dots == 1) actions->addObject(geode::cocos::CallFuncExt::create([lbl]() { lbl->setString("Loading."); }));
        else if (dots == 2) actions->addObject(geode::cocos::CallFuncExt::create([lbl]() { lbl->setString("Loading.."); }));
        else actions->addObject(geode::cocos::CallFuncExt::create([lbl]() { lbl->setString("Loading..."); }));
    }
    actions->addObject(CCFadeOut::create(0.5f));
    actions->addObject(CCRemoveSelf::create());
    lbl->runAction(CCSequence::create(actions));
}
static void applyMenuBackground(CCLayer* targetLayer, bool forceReload = false) {
    if (!targetLayer) return;

    if (shouldYieldToLevelThumbnails(targetLayer)) {
        clearLayerCustomBg(targetLayer);
        setDefaultLayerBgVisible(targetLayer, true);
        if (g_sharedPlayer) g_sharedPlayer->m_paused = false;
        return;
    }

    clearLayerCustomBg(targetLayer);

    bool isUrl = false;
    std::string sourceStr = resolveMediaSourceForLayer(targetLayer, isUrl);
    int dimPercent = 25;
    if (auto dimSet = Mod::get()->getSetting("dim-opacity")) {
        if (auto intSet = geode::cast::typeinfo_cast<IntSettingV3*>(dimSet.get())) {
            dimPercent = (int)intSet->getValue();
        }
    }

    if (!sourceStr.empty()) {
        setDefaultLayerBgVisible(targetLayer, false);
        if (isUrl) {
            #ifndef GEODE_IS_WINDOWS
            if (isYouTubeUrl(sourceStr)) { setDefaultLayerBgVisible(targetLayer, true); return; }
            startPlayerWithStreamOrFile(targetLayer, sourceStr, sourceStr, forceReload);
            return;
#else
            if (isYouTubeUrl(sourceStr)) {
                showYouTubeLoadingOverlay();
                if (!hasYtDlp()) {
                    setDefaultLayerBgVisible(targetLayer, true);
                    promptDownloadYtDlp();
                    return;
                }
                std::string cachedStream;
                {
                    std::lock_guard<std::mutex> lock(g_urlCacheMutex);
                    if (g_cachedYtUrl == sourceStr && !g_cachedDirectStream.empty()) {
                        cachedStream = g_cachedDirectStream;
                    }
                }
                if (!cachedStream.empty()) {
                    startPlayerWithStreamOrFile(targetLayer, cachedStream, sourceStr, forceReload);
                }
                else if (!g_resolvingUrl.exchange(true)) {
                    std::thread([sourceStr, forceReload]() {
                        std::string resolved = runYtDlpResolve(sourceStr);
                        g_resolvingUrl = false;
                        if (!resolved.empty() && isHttpUrl(resolved)) {
                            {
                                std::lock_guard<std::mutex> lock(g_urlCacheMutex);
                                g_cachedYtUrl = sourceStr;
                                g_cachedDirectStream = resolved;
                            }
                            Loader::get()->queueInMainThread([sourceStr, resolved, forceReload]() {
                                if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
                                    CCLayer* activeLayer = scene->getChildByType<MenuLayer>(0);
                                    if (!activeLayer) activeLayer = scene->getChildByType<CCLayer>(0);
                                    if (activeLayer) {
                                        startPlayerWithStreamOrFile(activeLayer, resolved, sourceStr, forceReload);
                                    }
                                }
                            });
                        }
                        else {
                            Loader::get()->queueInMainThread([resolved]() {
                                FLAlertLayer::create("YouTube Stream Error", ("yt-dlp returned:\n" + (resolved.empty() ? std::string("Empty response (yt-dlp not found or blocked)") : resolved.substr(0, 220))).c_str(), "OK")->show();
                            });
                        }
                    }).detach();
                }
            }
            else {
                #endif
            startPlayerWithStreamOrFile(targetLayer, sourceStr, sourceStr, forceReload);
            }
        }
        else if (isVideoFile(sourceStr)) {
            startPlayerWithStreamOrFile(targetLayer, sourceStr, sourceStr, forceReload);
        }
        else {
            if (g_sharedPlayer) {
                g_sharedPlayer->removeFromParent();
                g_sharedPlayer->release();
                g_sharedPlayer = nullptr;
                g_sharedVideoPath.clear();
            }
            auto bytesRes = file::readBinary(asp::fs::Path(sourceStr));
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

static void cyclePresetByHotkey() {
    auto scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    if (scene->getChildByType<PlayLayer>(0) || scene->getChildByType<LevelEditorLayer>(0)) return;
    if (scene->getChildByType<LevelSearchLayer>(0)) return;

    static const std::vector<std::string> presets = {
        "Default GD", "KOCMOC UNLEASHED", "GRIEF", "Custom File"
    };
    std::string cur = getStringSettingVal("bg-preset");
    size_t nextIdx = 0;
    for (size_t i = 0; i < presets.size(); ++i) {
        if (presets[i] == cur) {
            nextIdx = (i + 1) % presets.size();
            break;
        }
    }
    if (auto s = Mod::get()->getSetting("bg-preset")) {
        if (auto ss = geode::cast::typeinfo_cast<StringSettingV3*>(s.get())) {
            ss->setValue(presets[nextIdx]);
        }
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
        Loader::get()->queueInMainThread([]() { checkAndAttachPlaylistsBtn(); });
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

class PlaylistBtnHelper : public CCObject {
public:
    void onOpenPlaylists(CCObject*) {
        PlaylistsManagerPopup::create()->show();
    }
};

static bool hasOurSettingsText(CCNode* node) {
    if (!node) return false;
    std::string id = node->getID();
    if (id == "apply-button" || id == "reset-all-button") return true;
    if (auto* ta = typeinfo_cast<geode::SimpleTextArea*>(node)) {
        std::string s = ta->getText();
        if ((s.find("YouTube / Stream URL") != std::string::npos || s.find("Background Preset") != std::string::npos || s.find("Settings for Live Menu Background") != std::string::npos) || s.find("Live Menu Background") != std::string::npos) return true;
    }
    if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(node)) {
        std::string s = lbl->getString() ? lbl->getString() : "";
        if ((s.find("YouTube / Stream URL") != std::string::npos || s.find("Background Preset") != std::string::npos || s.find("Settings for Live Menu Background") != std::string::npos) || s.find("Live Menu Background") != std::string::npos) return true;
    }
    if (auto* ttf = typeinfo_cast<CCLabelTTF*>(node)) {
        std::string s = ttf->getString() ? ttf->getString() : "";
        if ((s.find("YouTube / Stream URL") != std::string::npos || s.find("Background Preset") != std::string::npos || s.find("Settings for Live Menu Background") != std::string::npos) || s.find("Live Menu Background") != std::string::npos) return true;
    }
    auto* children = node->getChildren();
    if (!children) return false;
    for (unsigned int i = 0; i < children->count(); ++i) {
        if (hasOurSettingsText(static_cast<CCNode*>(children->objectAtIndex(i)))) return true;
    }
    return false;
}

static void checkAndAttachPlaylistsBtn() {
    auto scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    auto* children = scene->getChildren();
    if (!children) return;
    for (unsigned int i = 0; i < children->count(); ++i) {
        auto* child = static_cast<CCNode*>(children->objectAtIndex(i));
        if (!child || typeinfo_cast<MenuLayer*>(child) != nullptr || child->getChildByID("live-bg-playlists-btn-menu")) continue;
        if (hasOurSettingsText(child)) {
            auto spr = CCSprite::createWithSpriteFrameName("GJ_mapPacksBtn_001.png");
            if (!spr) return;
            spr->setScale(0.62f);
            auto btn = CCMenuItemSpriteExtra::create(spr, child, menu_selector(PlaylistBtnHelper::onOpenPlaylists));
            auto menu = CCMenu::createWithItem(btn);
            menu->setID("live-bg-playlists-btn-menu");
            menu->setTouchPriority(-510);
            auto win = CCDirector::sharedDirector()->getWinSize();
            menu->setPosition({36.f, win.height / 2.f + 15.f});
            child->addChild(menu, 500);
            break;
        }
    }
}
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
class GlobalPlaylistBtnWatcher : public CCObject {
public:
    void onTick(float) { checkAndAttachPlaylistsBtn(); }
};

$execute {
    static auto* s_watcher = new GlobalPlaylistBtnWatcher();
    CCDirector::sharedDirector()->getScheduler()->scheduleSelector(
        schedule_selector(GlobalPlaylistBtnWatcher::onTick), s_watcher, 0.15f, false
    );
    g_onPlaylistSelectionChanged = []() {
        g_restartAfterGameplay = true;
        if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
            if (auto* mainMenu = scene->getChildByType<MenuLayer>(0)) {
                applyMenuBackground(mainMenu, true);
            }
            else if (auto* layer = scene->getChildByType<CCLayer>(0)) {
                applyMenuBackground(layer, true);
            }
        }
    };
    geode::listenForKeybindSettingPresses("skip-playlist-keybind", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && !repeat) {
            if (auto* activePl = PlaylistStore::get().getActive(); activePl && !activePl->items.empty()) {
                PlaylistStore::get().advanceAndGetNextSource();
                if (g_sharedPlayer) {
                    g_sharedPlayer->removeFromParentAndCleanup(true);
                    g_sharedPlayer = nullptr;
                }
                if (g_onPlaylistSelectionChanged) g_onPlaylistSelectionChanged();
            }
        }
    });

    geode::listenForKeybindSettingPresses("cycle-keybind", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && !repeat) {
            cyclePresetByHotkey();
        }
    });

    geode::listenForAllSettingChanges([](std::string_view key, std::shared_ptr<geode::SettingV3>) {
        if (key == "cycle-keybind" || key == "skip-playlist-keybind") {
            auto k1 = Mod::get()->getSettingValue<std::vector<Keybind>>("cycle-keybind");
            auto k2 = Mod::get()->getSettingValue<std::vector<Keybind>>("skip-playlist-keybind");
            bool conflict = false;
            for (auto const& a : k1) {
                for (auto const& b : k2) {
                    if (a == b) conflict = true;
                }
            }
            if (conflict) {
                if (auto kbSet = std::static_pointer_cast<geode::KeybindSettingV3>(Mod::get()->getSetting(key))) kbSet->setValue({});
                FLAlertLayer::create("Keybind Conflict", "This keybind is already assigned to another setting!", "OK")->show();
                return;
            }
        }
        if (enforceMutualSlotLock(key)) return;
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
