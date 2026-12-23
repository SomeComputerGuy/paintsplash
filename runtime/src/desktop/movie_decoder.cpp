#include "../hle/movie_decoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
}

#include <cstring>
#include <deque>

#include "../runtime.h"

namespace {

struct FreeContext { void operator()(AVCodecContext* c) const { avcodec_free_context(&c); } };
struct FreePacket { void operator()(AVPacket* p) const { av_packet_free(&p); } };
struct FreeFrame { void operator()(AVFrame* f) const { av_frame_free(&f); } };
using Frame = std::unique_ptr<AVFrame, FreeFrame>;

class Ffmpeg final : public MovieDecoder {
  public:
    bool start(const std::vector<uint8_t>& head) {
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        context_.reset(codec ? avcodec_alloc_context3(codec) : nullptr);
        packet_.reset(av_packet_alloc());
        if (!context_ || !packet_) return false;
        context_->extradata = static_cast<uint8_t*>(av_mallocz(head.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (!context_->extradata) return false;
        if (!head.empty()) std::memcpy(context_->extradata, head.data(), head.size());
        context_->extradata_size = static_cast<int>(head.size());
        context_->apply_cropping = 0;
        context_->thread_count = 1;
        return check(avcodec_open2(context_.get(), codec, nullptr));
    }

    bool feed(const std::vector<uint8_t>& unit, int64_t pts) override {
        if (av_new_packet(packet_.get(), static_cast<int>(unit.size())) < 0) return false;
        std::memcpy(packet_->data, unit.data(), unit.size());
        packet_->pts = pts;
        const int result = avcodec_send_packet(context_.get(), packet_.get());
        av_packet_unref(packet_.get());
        return check(result) && receive();
    }

    void finish() override {
        if (avcodec_send_packet(context_.get(), nullptr) >= 0) receive();
    }

    bool next(MoviePicture& out) override {
        if (frames_.empty()) return false;
        shown_ = std::move(frames_.front());
        frames_.pop_front();
        out.width = static_cast<uint32_t>(shown_->width);
        out.height = static_cast<uint32_t>(shown_->height);
        out.pts = shown_->pts;
        for (int i = 0; i < 3; i++) {
            out.planes[i] = shown_->data[i];
            out.strides[i] = shown_->linesize[i];
        }
        return true;
    }

  private:
    static bool check(int result) {
        char text[AV_ERROR_MAX_STRING_SIZE];
        if (result < 0) LOG("[h264] FFmpeg: %s", av_make_error_string(text, sizeof text, result));
        return result >= 0;
    }

    bool receive() {
        for (;;) {
            Frame frame(av_frame_alloc());
            if (!frame) return false;
            const int result = avcodec_receive_frame(context_.get(), frame.get());
            if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) return true;
            if (!check(result)) return false;
            if (frame->format != AV_PIX_FMT_YUV420P && frame->format != AV_PIX_FMT_YUVJ420P) return false;
            frames_.push_back(std::move(frame));
        }
    }

    std::unique_ptr<AVCodecContext, FreeContext> context_;
    std::unique_ptr<AVPacket, FreePacket> packet_;
    std::deque<Frame> frames_;
    Frame shown_;
};

}  // namespace

std::unique_ptr<MovieDecoder> MovieDecoder::open(const std::vector<uint8_t>& head) {
    auto decoder = std::make_unique<Ffmpeg>();
    if (!decoder->start(head)) return nullptr;
    return decoder;
}
