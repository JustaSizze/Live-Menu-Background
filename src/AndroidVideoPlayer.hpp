#pragma once
#ifndef GEODE_IS_WINDOWS
#include <Geode/Geode.hpp>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

using namespace geode::prelude;

static bool isHttpUrl(std::string const& s) {
    return s.find("http://") == 0 || s.find("https://") == 0;
}
static bool isYouTubeUrl(std::string const& s) {
    return s.find("youtube.com") != std::string::npos || s.find("youtu.be") != std::string::npos;
}
static void checkAndAttachPlaylistsBtn();

class MenuVideoPlayer : public CCNode {
public:
    AMediaExtractor* m_extractor = nullptr;
    AMediaCodec* m_codec = nullptr;
    int m_fd = -1;
    CCTexture2D* m_texture = nullptr;
    CCSprite* m_sprite = nullptr;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    double m_frameInterval = 1.0 / 30.0;
    bool m_inputEOS = false;

    std::vector<uint8_t> m_frontBuffer;
    std::vector<uint8_t> m_backBuffer;
    std::mutex m_frameMutex;
    std::thread m_decodeThread;
    std::atomic<bool> m_running{ false };
    std::atomic<bool> m_hasNewFrame{ false };
    std::atomic<bool> m_paused{ false };
    std::atomic<bool> m_restartRequested{ false };

    static MenuVideoPlayer* create(std::string const& path) {
        auto ret = new MenuVideoPlayer();
        if (ret && ret->initWithFile(path)) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret); return nullptr;
    }

    ~MenuVideoPlayer() override {
        this->unscheduleUpdate();
        m_running = false;
        if (m_decodeThread.joinable()) m_decodeThread.join();
        if (m_codec) { AMediaCodec_stop(m_codec); AMediaCodec_delete(m_codec); m_codec = nullptr; }
        if (m_extractor) { AMediaExtractor_delete(m_extractor); m_extractor = nullptr; }
        if (m_fd >= 0) { close(m_fd); m_fd = -1; }
        if (m_texture) { m_texture->release(); m_texture = nullptr; }
    }
    bool initWithFile(std::string const& path) {
        if (!CCNode::init()) return false;
        m_extractor = AMediaExtractor_new();
        if (!m_extractor) return false;
        media_status_t st = isHttpUrl(path) ? AMediaExtractor_setDataSource(m_extractor, path.c_str()) : AMEDIA_ERROR_UNKNOWN;
        if (!isHttpUrl(path)) {
            m_fd = open(path.c_str(), O_RDONLY);
            struct stat sb{};
            if (m_fd < 0 || fstat(m_fd, &sb) != 0) return false;
            st = AMediaExtractor_setDataSourceFd(m_extractor, m_fd, 0, sb.st_size);
        }
        if (st != AMEDIA_OK) return false;
        size_t numTracks = AMediaExtractor_getTrackCount(m_extractor);
        AMediaFormat* format = nullptr; const char* mime = nullptr;
        for (size_t i = 0; i < numTracks; ++i) {
            AMediaFormat* fmt = AMediaExtractor_getTrackFormat(m_extractor, i); const char* m = nullptr;
            if (AMediaFormat_getString(fmt, AMEDIAFORMAT_KEY_MIME, &m) && m && strncmp(m, "video/", 6) == 0) {
                AMediaExtractor_selectTrack(m_extractor, i); format = fmt; mime = m; break;
            }
            AMediaFormat_delete(fmt);
        }
        if (!format || !mime) return false;
        int32_t w = 0, h = 0, fps = 30;
        AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &w);
        AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &h);
        if (AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_FRAME_RATE, &fps) && fps >= 10 && fps <= 120) m_frameInterval = 1.0 / (double)fps;
        if (w <= 0 || h <= 0) { AMediaFormat_delete(format); return false; }
        m_width = (uint32_t)w; m_height = (uint32_t)h;
        m_codec = AMediaCodec_createDecoderByType(mime);
        if (!m_codec || AMediaCodec_configure(m_codec, format, nullptr, nullptr, 0) != AMEDIA_OK) { AMediaFormat_delete(format); return false; }
        AMediaFormat_delete(format);
        if (AMediaCodec_start(m_codec) != AMEDIA_OK) return false;
        size_t bufSize = (size_t)m_width * m_height * 4;
        m_frontBuffer.resize(bufSize, 0); m_backBuffer.resize(bufSize, 0);
        if (!decodeOneFrame(m_frontBuffer)) return false;
        m_texture = new CCTexture2D();
        if (!m_texture->initWithData(m_frontBuffer.data(), kCCTexture2DPixelFormat_RGBA8888, m_width, m_height, CCSizeMake((float)m_width, (float)m_height))) return false;
        m_sprite = CCSprite::createWithTexture(m_texture);
        if (!m_sprite) return false;
        auto winSize = CCDirector::sharedDirector()->getWinSize();
        m_sprite->setScale(std::max(winSize.width / m_sprite->getContentSize().width, winSize.height / m_sprite->getContentSize().height) * 1.14f);
        m_sprite->setPosition(winSize / 2); this->addChild(m_sprite);
        m_running = true;
        m_decodeThread = std::thread([this]() {
            using clock = std::chrono::steady_clock;
            auto nextTick = clock::now();
            auto step = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(m_frameInterval));
            while (m_running) {
                if (m_paused) { std::this_thread::sleep_for(std::chrono::milliseconds(30)); nextTick = clock::now(); continue; }
                if (m_restartRequested.exchange(false) && m_extractor && m_codec) {
                    AMediaExtractor_seekTo(m_extractor, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC); AMediaCodec_flush(m_codec); m_inputEOS = false; nextTick = clock::now();
                }
                nextTick += step;
                if (!m_hasNewFrame && decodeOneFrame(m_backBuffer)) {
                    std::lock_guard<std::mutex> lock(m_frameMutex); m_frontBuffer.swap(m_backBuffer); m_hasNewFrame = true;
                }
                auto now = clock::now();
                if (nextTick > now) std::this_thread::sleep_until(nextTick); else nextTick = now;
            }
        });
        this->scheduleUpdate(); return true;
    }

    static inline uint8_t clampByte(int v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }
    bool decodeOneFrame(std::vector<uint8_t>& targetBuf) {
        if (!m_codec || !m_extractor) return false;
        for (int tries = 0; tries < 40 && m_running; ++tries) {
            if (!m_inputEOS) {
                ssize_t inIdx = AMediaCodec_dequeueInputBuffer(m_codec, 5000);
                if (inIdx >= 0) {
                    size_t inSize = 0;
                    uint8_t* inBuf = AMediaCodec_getInputBuffer(m_codec, inIdx, &inSize);
                    ssize_t sampleSize = AMediaExtractor_readSampleData(m_extractor, inBuf, inSize);
                    if (sampleSize < 0) {
                        AMediaExtractor_seekTo(m_extractor, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
                        sampleSize = AMediaExtractor_readSampleData(m_extractor, inBuf, inSize);
                    }
                    if (sampleSize > 0) {
                        int64_t pts = AMediaExtractor_getSampleTime(m_extractor);
                        AMediaCodec_queueInputBuffer(m_codec, inIdx, 0, sampleSize, pts, 0);
                        AMediaExtractor_advance(m_extractor);
                    } else {
                        AMediaCodec_queueInputBuffer(m_codec, inIdx, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        m_inputEOS = true;
                    }
                }
            }
            AMediaCodecBufferInfo info{};
            ssize_t outIdx = AMediaCodec_dequeueOutputBuffer(m_codec, &info, 8000);
            if (outIdx >= 0) {
                size_t outSize = 0;
                uint8_t* outBuf = AMediaCodec_getOutputBuffer(m_codec, outIdx, &outSize);
                if (outBuf && info.size > 0) {
                    AMediaFormat* outFmt = AMediaCodec_getOutputFormat(m_codec);
                    int32_t stride = (int32_t)m_width, sliceH = (int32_t)m_height, colorFmt = 0;
                    AMediaFormat_getInt32(outFmt, AMEDIAFORMAT_KEY_STRIDE, &stride);
                    AMediaFormat_getInt32(outFmt, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &sliceH);
                    AMediaFormat_getInt32(outFmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, &colorFmt);
                    AMediaFormat_delete(outFmt);
                    if (stride <= 0) stride = (int32_t)m_width;
                    if (sliceH <= 0) sliceH = (int32_t)m_height;
                    const uint8_t* yPlane = outBuf + info.offset;
                    const uint8_t* uvPlane = yPlane + (size_t)stride * sliceH;
                    bool semiPlanar = (colorFmt == 21 || colorFmt == 0x7FA30C04 || colorFmt == 0x7FA30C06);
                    size_t planeSize = (size_t)(stride / 2) * (sliceH / 2);
                    for (uint32_t y = 0; y < m_height; ++y) {
                        for (uint32_t x = 0; x < m_width; ++x) {
                            int Y = (int)yPlane[y * stride + x] - 16, U = 0, V = 0;
                            size_t uvIdx = (y / 2) * (stride / 2) + (x / 2);
                            if (semiPlanar) {
                                U = (int)uvPlane[(y / 2) * stride + (x & ~1)] - 128;
                                V = (int)uvPlane[(y / 2) * stride + (x & ~1) + 1] - 128;
                            } else if (uvIdx + planeSize < outSize) {
                                U = (int)uvPlane[uvIdx] - 128;
                                V = (int)uvPlane[planeSize + uvIdx] - 128;
                            }
                            int c = 298 * Y;
                            size_t dstIdx = ((size_t)y * m_width + x) * 4;
                            targetBuf[dstIdx + 0] = clampByte((c + 409 * V + 128) >> 8);
                            targetBuf[dstIdx + 1] = clampByte((c - 100 * U - 208 * V + 128) >> 8);
                            targetBuf[dstIdx + 2] = clampByte((c + 516 * U + 128) >> 8);
                            targetBuf[dstIdx + 3] = 255;
                        }
                    }
                }
                AMediaCodec_releaseOutputBuffer(m_codec, outIdx, false);
                if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                    AMediaExtractor_seekTo(m_extractor, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
                    AMediaCodec_flush(m_codec);
                    m_inputEOS = false;
                }
                return true;
            }
        }
        return false;
    }

    void update(float dt) override {
        checkAndAttachPlaylistsBtn();
        if (!m_paused && !this->getParent()) {
            if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
                for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
                    if (auto* layer = typeinfo_cast<CCLayer*>(child)) {
                        if (!typeinfo_cast<PlayLayer*>(layer) && !typeinfo_cast<LevelEditorLayer*>(layer)) {
                            this->setZOrder(-10); layer->addChild(this); break;
                        }
                    }
                }
            }
        }
        if (m_hasNewFrame && m_texture && m_frameMutex.try_lock()) {
            glBindTexture(GL_TEXTURE_2D, m_texture->getName());
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_width, m_height, GL_RGBA, GL_UNSIGNED_BYTE, m_frontBuffer.data());
            m_hasNewFrame = false; m_frameMutex.unlock();
        }
    }
};
#endif