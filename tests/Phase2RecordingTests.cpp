#include "Phase2TestKit.h"
#include "recording/AnimationExport.h"

#include <mfapi.h>
#include <fstream>
#include <iterator>
#include <gif_lib.h>
#include <webp/demux.h>

using namespace screenshot;
namespace phase2 {
namespace {

constexpr int64_t Seconds = 10000000;
constexpr PointPx Size{64, 48};

void RecordingClockMonotonic() {
    const RecordingClock clock(3 * Seconds, 30);
    int64_t next{};
    for (uint64_t frame = 0; frame < 300; ++frame) {
        const auto time = clock.VideoAt(frame);
        Check(time.time == next && time.duration > 0, "video tick gap");
        next += time.duration;
    }
    Check(next == 10 * Seconds && clock.RelativeToStart(4 * Seconds) == Seconds, "media clock drift");
}

void RecordingAudioGap() {
    const int64_t origin = 3 * Seconds;
    const AudioChunk mono{origin + 10000, 48000, 1, std::vector<float>(48, 0.5f)};
    const auto pcm = MixAudio(std::span(&mono, 1), origin, 0, 144);
    Check(pcm[0] == 0 && pcm[94] == 0 && pcm[96] > 16000 && pcm[97] == pcm[96] && pcm[192] == 0,
          "silence and mono packet alignment");
    Check(RecordingClock::AudioAt(48000) == Seconds, "audio clock drift");
}

void VideoEvenDimensions() {
    Check(RecordingExtent({0, 0, 3840, 2160}) == PointPx{1920, 1080}, "recording size limit");
    Check(RecordingExtent({0, 0, 101, 61}) == PointPx{100, 60}, "even recording dimensions");
    auto pixels = Solid(4, 4, {0, 0, 255, 255});
    const auto image = ToNv12(pixels, {4, 4});
    Check(image.size() == 24 && image[16] != image[17], "NV12 planes");
}

RecordingArtifact SyntheticMp4(const std::filesystem::path& dir, bool audio) {
    const auto path = std::make_shared<const std::filesystem::path>(dir / L"fixture.mp4");
    Mp4Writer writer;
    const RecordingOptions options{Size, 10, audio, false, false};
    Check(SUCCEEDED(writer.Open(*path, options)), "open software H.264/AAC sink");
    const auto first = ToNv12(Solid(Size.x, Size.y, {12, 30, 190, 255}), Size);
    const auto last = ToNv12(Solid(Size.x, Size.y, {200, 25, 18, 255}), Size);
    const RecordingClock clock(0, 10);
    std::vector<int16_t> silence(4800 * 2);
    for (uint64_t index = 0; index < 6; ++index) {
        Check(SUCCEEDED(writer.WriteVideo(index < 3 ? first : last, clock.VideoAt(index))), "write synthetic video frame");
        if (audio) Check(SUCCEEDED(writer.WriteAudio(silence, clock.VideoAt(index))), "write synthetic PCM");
    }
    Check(SUCCEEDED(writer.Finalize()), "finalize synthetic mp4");
    return {path, writer.Hardware(), false, clock.VideoAt(6).time};
}

void RecorderStopFinalize() {
    RecordingSession session({Size, 10, false, false, false});
    const auto start = MediaClockNow();
    Check(SUCCEEDED(session.Receive(Solid(Size.x, Size.y, {16, 96, 208, 255}), start)), "receive first frame");
    const auto result = session.Stop(start + Seconds / 5);
    Check(std::holds_alternative<RecordingArtifact>(result), "stop should publish a finalized file");
    const auto& recording = std::get<RecordingArtifact>(result);
    Check(std::filesystem::file_size(recording.Path()) > 0 && recording.duration >= Seconds / 5, "final video");
}

void Mp4SyntheticRoundTrip() {
    TemporaryDirectory temporary;
    const auto artifact = SyntheticMp4(temporary.path, true);
    Check(!artifact.hardware, "fixture should use software");
    MediaRuntime runtime;
    winrt::check_hresult(runtime.Status());
    winrt::com_ptr<IMFSourceReader> reader;
    winrt::check_hresult(MFCreateSourceReaderFromURL(artifact.Path().c_str(), nullptr, reader.put()));
    winrt::com_ptr<IMFMediaType> video;
    winrt::com_ptr<IMFMediaType> audio;
    constexpr auto videoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    constexpr auto audioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    winrt::check_hresult(reader->GetNativeMediaType(videoStream, 0, video.put()));
    winrt::check_hresult(reader->GetNativeMediaType(audioStream, 0, audio.put()));
    GUID videoCodec{}, audioCodec{};
    winrt::check_hresult(video->GetGUID(MF_MT_SUBTYPE, &videoCodec));
    winrt::check_hresult(audio->GetGUID(MF_MT_SUBTYPE, &audioCodec));
    Check(videoCodec == MFVideoFormat_H264 && audioCodec == MFAudioFormat_AAC, "mp4 stream types");
    DWORD flags{};
    LONGLONG timestamp{};
    winrt::com_ptr<IMFSample> sample;
    winrt::check_hresult(reader->ReadSample(videoStream, 0, nullptr, &flags,
                                           &timestamp, sample.put()));
    Check(static_cast<bool>(sample), "read encoded sample");
}

void AnimationRoundTrip() {
    TemporaryDirectory temporary;
    const auto source = SyntheticMp4(temporary.path, false);
    const auto gifPath = temporary.path / L"result.gif";
    const auto webpPath = temporary.path / L"result.webp";
    Check(SUCCEEDED(ExportAnimation(source, {AnimationFormat::Gif, 15, 64}, gifPath, false, {})), "GIF export");
    Check(SUCCEEDED(ExportAnimation(source, {AnimationFormat::WebP, 10, 64}, webpPath, false, {})), "WebP export");

    std::ifstream gifInput(gifPath, std::ios::binary);
    int gifError{};
    auto* gif = DGifOpen(&gifInput, [](GifFileType* target, GifByteType* out, int bytes) {
        auto& stream = *static_cast<std::ifstream*>(target->UserData);
        stream.read(reinterpret_cast<char*>(out), bytes);
        return static_cast<int>(stream.gcount());
    }, &gifError);
    Check(gif != nullptr, "GIF read");
    const auto closeGif = [](GifFileType* file) { int error{}; DGifCloseFile(file, &error); };
    std::unique_ptr<GifFileType, decltype(closeGif)> original(gif, closeGif);
    Check(DGifSlurp(gif) == GIF_OK && gif->ImageCount == 9, "GIF frame count at 15 fps");
    int duration{};
    for (int frame = 0; frame < gif->ImageCount; ++frame) {
        GraphicsControlBlock info{};
        Check(DGifSavedExtensionToGCB(gif, frame, &info) == GIF_OK, "GIF frame timing");
        duration += info.DelayTime * 10;
    }
    Check(duration == 600 && gif->SavedImages[0].RasterBits[0] != gif->SavedImages[8].RasterBits[0],
          "GIF duration and content");

    std::ifstream input(webpPath, std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), {}};
    const WebPData data{bytes.data(), bytes.size()};
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> decoder(
        WebPAnimDecoderNew(&data, nullptr), WebPAnimDecoderDelete);
    WebPAnimInfo info{};
    Check(decoder && WebPAnimDecoderGetInfo(decoder.get(), &info) && info.frame_count == 6, "WebP frame count");
    int time{};
    uint8_t* rgba{};
    uint8_t firstRed{};
    for (unsigned frame = 0; frame < info.frame_count; ++frame) {
        Check(WebPAnimDecoderGetNext(decoder.get(), &rgba, &time) != 0, "WebP frame decode");
        if (!frame) firstRed = rgba[0];
    }
    Check(time == 600 && firstRed > rgba[0] + 50, "WebP duration and content");
}

void VideoExportCancellation() {
    TemporaryDirectory temporary;
    const auto existing = temporary.path / L"existing.webp";
    std::ofstream(existing, std::ios::binary) << "kept";
    std::stop_source stop;
    stop.request_stop();
    RecordingArtifact placeholder{std::make_shared<const std::filesystem::path>(temporary.path / L"unused.mp4")};
    Check(ExportAnimation(placeholder, {AnimationFormat::WebP, 10, 64}, existing, true, stop.get_token()) == E_ABORT,
          "early cancellation");
    std::ifstream file(existing, std::ios::binary);
    Check(std::string(std::istreambuf_iterator<char>(file), {}) == "kept", "cancelled export replaced existing file");
}

}

void AddRecordingTests(std::vector<Test>& out) {
    out.insert(out.end(), {{"RecordingClockMonotonic", RecordingClockMonotonic}, {"RecordingAudioGap", RecordingAudioGap},
        {"VideoEvenDimensions", VideoEvenDimensions}, {"RecorderStopFinalize", RecorderStopFinalize},
        {"Mp4SyntheticRoundTrip", Mp4SyntheticRoundTrip}});
    out.insert(out.end(), {{"AnimationRoundTrip", AnimationRoundTrip}, {"VideoExportCancellation", VideoExportCancellation}});
}
}
