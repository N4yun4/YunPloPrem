// Pembungkus kecil FFmpeg yang dipakai bersama oleh pembaca dan penyimpan video.
#pragma once
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace ff {

[[noreturn]] inline void fail(const std::string& why) { throw std::runtime_error(why); }

template <auto F> struct Free { template <class T> void operator()(T* p) const { F(&p); } };
using Format = std::unique_ptr<AVFormatContext, Free<avformat_close_input>>;
using CodecCtx = std::unique_ptr<AVCodecContext, Free<avcodec_free_context>>;
using Packet = std::unique_ptr<AVPacket, Free<av_packet_free>>;
using Frame = std::unique_ptr<AVFrame, Free<av_frame_free>>;
using Ref = std::unique_ptr<AVBufferRef, Free<av_buffer_unref>>;

template <class T> T made(T p) { if (!p) throw std::bad_alloc(); return p; }

inline std::string urlOf(const std::filesystem::path& file) {
    const auto u8 = std::filesystem::absolute(file).generic_u8string();
    return "file:" + std::string(u8.begin(), u8.end());
}

inline Format openFile(const std::filesystem::path& file) {
    const std::string url = urlOf(file);
    AVFormatContext* raw = nullptr;
    const int e = avformat_open_input(&raw, url.c_str(), nullptr, nullptr);
    if (e == AVERROR(ENOENT)) fail("Berkas tidak ditemukan.");
    if (e == AVERROR(EACCES)) fail("Berkas tidak boleh dibaca. Mungkin sedang dipakai program lain.");
    if (e < 0) fail("Berkas ini bukan video, atau kepalanya rusak.");
    Format f(raw);
    if (avformat_find_stream_info(f.get(), nullptr) < 0) fail("Berkas ini bukan video, atau isinya rusak.");
    return f;
}

}  // namespace ff
