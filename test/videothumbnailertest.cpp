#include <algorithm>

#include <catch.hpp>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <vector>

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/dovi_meta.h>
}

#include "libffmpegthumbnailer/histogram.h"
#include "libffmpegthumbnailer/histogramutils.h"
#include "libffmpegthumbnailer/imagetypes.h"
#include "libffmpegthumbnailer/videothumbnailer.h"

namespace ffmpegthumbnailer {

TEST_CASE("Adam7 PNG and APNG thumbnails match non-interlaced thumbnails")
{
    // Fixtures use ffmpeg's testsrc=size=32x24, with -flags +ildct for Adam7.
    // APNG fixtures contain three frames at rate=2, encoded with -plays 1.
    VideoThumbnailer thumbnailer;
    int width = 32;
    int height = 24;

    SECTION("Original size")
    {
        thumbnailer.setThumbnailSize(0);
    }

    SECTION("Scaled")
    {
        thumbnailer.setThumbnailSize(16);
        width = 16;
        height = 12;
    }

    for (const auto* extension : {".png", ".apng"}) {
        INFO(extension);
        std::vector<uint8_t> progressive;
        std::vector<uint8_t> interlaced;
        thumbnailer.generateThumbnail(std::string(TEST_DATADIR) + "/test_progressive" + extension, Rgb, progressive);
        const auto info = thumbnailer.generateThumbnail(std::string(TEST_DATADIR) + "/test_interlaced" + extension, Rgb, interlaced);

        CHECK(info.width == width);
        CHECK(info.height == height);
        REQUIRE_FALSE(progressive.empty());
        CHECK(interlaced == progressive);
    }
}

TEST_CASE("Dolby Vision stream configuration without decoded metadata")
{
    const std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";
    VideoThumbnailer thumbnailer;
    thumbnailer.setThumbnailSize(32);
    thumbnailer.setSeekPercentage(0);

    auto openContext = [&](int profile, int compatibility) {
        AVFormatContext* raw = nullptr;
        const int result = avformat_open_input(&raw, input.c_str(), nullptr, nullptr);
        auto close = [](AVFormatContext* context) { avformat_close_input(&context); };
        std::unique_ptr<AVFormatContext, decltype(close)> context(raw, close);
        REQUIRE(result >= 0);
        // Discover the FLV video stream, leaving full stream-info probing to
        // the thumbnailer so it receives a freshly opened context.
        int video = -1;
        while (video < 0) {
            AVPacket packet{};
            const int read = av_read_frame(context.get(), &packet);
            if (read >= 0 && context->streams[packet.stream_index]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                video = packet.stream_index;
            }
            av_packet_unref(&packet);
            REQUIRE(read >= 0);
        }
        REQUIRE(av_seek_frame(context.get(), video, 0, AVSEEK_FLAG_BACKWARD) >= 0);
        auto* parameters = context->streams[video]->codecpar;
        auto* sideData = av_packet_side_data_new(&parameters->coded_side_data, &parameters->nb_coded_side_data,
                                                AV_PKT_DATA_DOVI_CONF, sizeof(AVDOVIDecoderConfigurationRecord), 0);
        REQUIRE(sideData != nullptr);
        auto* config = reinterpret_cast<AVDOVIDecoderConfigurationRecord*>(sideData->data);
        *config = {};
        config->dv_version_major = 1;
        config->dv_profile = profile;
        config->dv_level = 6;
        config->rpu_present_flag = 1;
        config->bl_present_flag = 1;
        config->dv_bl_signal_compatibility_id = compatibility;
        return context;
    };

    SECTION("Incompatible base layers require decoded Dolby Vision metadata")
    {
        for (int profile : {5, 8}) {
            for (int compatibility : {0, 1, 2, 4}) {
                if (profile == 8 && compatibility != 0) {
                    continue;
                }
                INFO("profile=" << profile << ", compatibility=" << compatibility);
                auto context = openContext(profile, compatibility);
                std::vector<uint8_t> buffer;
                CHECK_THROWS_MATCHES(thumbnailer.generateThumbnail(input, Rgb, buffer, context.get()), std::logic_error,
                    Catch::Matchers::Message("Dolby Vision input has no decoded Dolby Vision metadata; cannot render its colors correctly"));
            }
        }
    }

    SECTION("Profile 8 compatible base layers retain ordinary SDR output")
    {
        std::vector<uint8_t> reference;
        const auto expected = thumbnailer.generateThumbnail(input, Rgb, reference);
        REQUIRE_FALSE(reference.empty());
        for (int compatibility : {1, 2, 4}) {
            INFO("compatibility=" << compatibility);
            auto context = openContext(8, compatibility);
            // Only inject stream configuration: fake decoded DoVi metadata
            // would send this SDR fixture into the renderer with invalid data.
            std::vector<uint8_t> buffer;
            const auto actual = thumbnailer.generateThumbnail(input, Rgb, buffer, context.get());
            CHECK(actual.width == expected.width);
            CHECK(actual.height == expected.height);
            CHECK(buffer == reference);
        }
    }
}

TEST_CASE("Requested width and height apply to the rotated thumbnail")
{
    const std::string input = std::string(TEST_DATADIR) + "/test_progressive.apng";
    VideoThumbnailer thumbnailer;
    thumbnailer.setSeekPercentage(0);

    auto generate = [&](const std::string& size, double rotation) {
        AVFormatContext* raw = nullptr;
        const int result = avformat_open_input(&raw, input.c_str(), nullptr, nullptr);
        auto close = [](AVFormatContext* context) { avformat_close_input(&context); };
        std::unique_ptr<AVFormatContext, decltype(close)> context(raw, close);
        REQUIRE(result >= 0);
        auto* parameters = context->streams[0]->codecpar;
        auto* sideData = av_packet_side_data_new(&parameters->coded_side_data, &parameters->nb_coded_side_data,
                                                AV_PKT_DATA_DISPLAYMATRIX, sizeof(int32_t) * 9, 0);
        REQUIRE(sideData != nullptr);
        av_display_rotation_set(reinterpret_cast<int32_t*>(sideData->data), rotation);
        std::vector<uint8_t> buffer;
        thumbnailer.setThumbnailSize(size);
        return thumbnailer.generateThumbnail(input, Rgb, buffer, context.get());
    };

    // The 32x24 fixture is displayed as 24x32 after a quarter turn.
    for (double rotation : {-90.0, 90.0}) {
        INFO("rotation=" << rotation);
        auto info = generate("w=12", rotation);
        CHECK(info.width == 12);
        CHECK(info.height == 16);

        info = generate("h=16", rotation);
        CHECK(info.width == 12);
        CHECK(info.height == 16);

        info = generate("w=64:h=16", rotation);
        CHECK(info.width == 12);
        CHECK(info.height == 16);

        info = generate("16", rotation);
        CHECK(info.width == 12);
        CHECK(info.height == 16);
    }

    const auto info = generate("w=16", 180.0);
    CHECK(info.width == 16);
    CHECK(info.height == 12);
}

TEST_CASE("Thumbnails follow the rotation and mirroring of the display matrix")
{
    const std::string input = std::string(TEST_DATADIR) + "/test_progressive.apng";
    const int width = 32;
    const int height = 24;
    VideoThumbnailer thumbnailer;
    thumbnailer.setSeekPercentage(0);
    thumbnailer.setThumbnailSize(0);

    // A video pixel at (x, y) is displayed at (a * x + c * y, b * x + d * y).
    auto generate = [&](int a, int b, int c, int d, std::vector<uint8_t>& buffer) {
        AVFormatContext* raw = nullptr;
        const int result = avformat_open_input(&raw, input.c_str(), nullptr, nullptr);
        auto close = [](AVFormatContext* context) { avformat_close_input(&context); };
        std::unique_ptr<AVFormatContext, decltype(close)> context(raw, close);
        REQUIRE(result >= 0);
        auto* parameters = context->streams[0]->codecpar;
        auto* sideData = av_packet_side_data_new(&parameters->coded_side_data, &parameters->nb_coded_side_data,
                                                AV_PKT_DATA_DISPLAYMATRIX, sizeof(int32_t) * 9, 0);
        REQUIRE(sideData != nullptr);
        const int32_t one = 1 << 16;
        const int32_t matrix[9] = {a * one, b * one, 0, c * one, d * one, 0, 0, 0, 1 << 30};
        std::copy(std::begin(matrix), std::end(matrix), reinterpret_cast<int32_t*>(sideData->data));
        return thumbnailer.generateThumbnail(input, Rgb, buffer, context.get());
    };

    std::vector<uint8_t> source;
    generate(1, 0, 0, 1, source);
    REQUIRE(source.size() == width * height * 3);

    for (const auto& m : std::vector<std::vector<int>>{
             {1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}, // rotated
             {-1, 0, 0, 1}, {1, 0, 0, -1}, {0, 1, 1, 0}, {0, -1, -1, 0}, // mirrored
         }) {
        INFO("matrix=" << m[0] << " " << m[1] << " " << m[2] << " " << m[3]);
        const int displayWidth = m[0] != 0 ? width : height;
        const int displayHeight = m[0] != 0 ? height : width;
        std::vector<uint8_t> expected(source.size());
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const int displayX = m[0] * x + m[2] * y + (m[0] + m[2] < 0 ? displayWidth - 1 : 0);
                const int displayY = m[1] * x + m[3] * y + (m[1] + m[3] < 0 ? displayHeight - 1 : 0);
                std::copy_n(&source[(y * width + x) * 3], 3, &expected[(displayY * displayWidth + displayX) * 3]);
            }
        }

        std::vector<uint8_t> thumbnail;
        const auto info = generate(m[0], m[1], m[2], m[3], thumbnail);
        CHECK(info.width == displayWidth);
        CHECK(info.height == displayHeight);
        CHECK((thumbnail == expected));
    }
}

TEST_CASE("C++ API Usage")
{
    Histogram<int> histogram;

    VideoFrame frame;
    frame.width    = 10;
    frame.height   = 10;
    frame.lineSize = 30;
    frame.frameData.resize(300);

    VideoThumbnailer videoThumbnailer;

    videoThumbnailer.setLogCallback([](ThumbnailerLogLevel, const std::string& msg) {
        std::cout << msg << std::endl;
    });

    SECTION("CreateThumb")
    {
        std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";

        std::vector<uint8_t> buffer;
        videoThumbnailer.generateThumbnail(input, Png, buffer);
        CHECK_FALSE(buffer.empty());
    }

    SECTION("SmartFrameSelectionFallsBackOnShortVideos")
    {
        // The fixture has three frames, fewer than smart frame selection decodes.
        const std::string input = std::string(TEST_DATADIR) + "/test_progressive.apng";

        std::vector<uint8_t> expected;
        videoThumbnailer.generateThumbnail(input, Rgb, expected);
        REQUIRE_FALSE(expected.empty());

        std::vector<uint8_t> buffer;
        videoThumbnailer.setSmartFrameSelection(true);
        videoThumbnailer.generateThumbnail(input, Rgb, buffer);
        CHECK(buffer == expected);
    }

    SECTION("CreateThumbStringSize")
    {
        std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";

        std::vector<uint8_t> buffer;
        videoThumbnailer.setThumbnailSize("w=128:h=-1");
        auto info = videoThumbnailer.generateThumbnail(input, Png, buffer);
        CHECK_FALSE(buffer.empty());
        CHECK(128 == info.width);
        CHECK(info.height > 0);
    }

    SECTION("CreateThumbRawData")
    {
        std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";

        std::vector<uint8_t> buffer;
        videoThumbnailer.generateThumbnail(input, Rgb, buffer);
        CHECK_FALSE(buffer.empty());
    }

    SECTION("RestrictInputProtocols")
    {
        const std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";
        std::vector<uint8_t> buffer;

        videoThumbnailer.generateThumbnail("concat:" + input, Rgb, buffer);
        CHECK_FALSE(buffer.empty());
        videoThumbnailer.generateThumbnail("subfile:" + input, Rgb, buffer);
        CHECK_FALSE(buffer.empty());

        videoThumbnailer.setAllowedProtocols("file,pipe");
        CHECK_THROWS_AS(videoThumbnailer.generateThumbnail("concat:" + input, Rgb, buffer), std::logic_error);
        CHECK_THROWS_AS(videoThumbnailer.generateThumbnail("subfile:" + input, Rgb, buffer), std::logic_error);

        videoThumbnailer.setAllowedProtocols("file,concat");
        videoThumbnailer.generateThumbnail("concat:" + input, Rgb, buffer);
        CHECK_FALSE(buffer.empty());

        // Allowing the wrapper must not allow its underlying file protocol.
        videoThumbnailer.setAllowedProtocols("concat");
        CHECK_THROWS_AS(videoThumbnailer.generateThumbnail("concat:" + input, Rgb, buffer), std::logic_error);

        videoThumbnailer.setAllowedProtocols("");
        CHECK_THROWS_AS(videoThumbnailer.generateThumbnail(input, Rgb, buffer), std::logic_error);
    }

    SECTION("RestrictInputProtocolsWithParameterizedConstructor")
    {
        VideoThumbnailer thumbnailer(128, false, true, 8, false);
        std::vector<uint8_t> buffer;
        const std::string input = "concat:" + std::string(TEST_DATADIR) + "/test_sample.flv";
        thumbnailer.generateThumbnail(input, Rgb, buffer);
        CHECK_FALSE(buffer.empty());
        thumbnailer.setAllowedProtocols("file,pipe");
        CHECK_THROWS_AS(thumbnailer.generateThumbnail(input, Rgb, buffer), std::logic_error);
    }

    SECTION("SpecifyInvalidSize")
    {
        CHECK_THROWS_AS(videoThumbnailer.setThumbnailSize("w="), std::invalid_argument);
        CHECK_THROWS_AS(videoThumbnailer.setThumbnailSize("h="), std::invalid_argument);
        CHECK_THROWS_AS(videoThumbnailer.setThumbnailSize("w=?"), std::invalid_argument);
        CHECK_THROWS_AS(videoThumbnailer.setThumbnailSize("h=?"), std::invalid_argument);
    }

    SECTION("CreateThumbSpecifyWidth")
    {
        std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";

        std::vector<uint8_t> buffer;
        videoThumbnailer.setThumbnailSize("w=64");
        videoThumbnailer.generateThumbnail(input, Png, buffer);
        CHECK_FALSE(buffer.empty());
    }

    SECTION("CreateThumbSpecifyHeight")
    {
        std::string input = std::string(TEST_DATADIR) + "/test_sample.flv";

        std::vector<uint8_t> buffer;
        videoThumbnailer.setThumbnailSize("h=64");
        videoThumbnailer.generateThumbnail(input, Png, buffer);
        CHECK_FALSE(buffer.empty());
    }

    SECTION("CreateThumbNonAscii")
    {
        std::string input = std::string(TEST_DATADIR) + "/test_Кругом_шумел.flv";

        std::vector<uint8_t> buffer;
        videoThumbnailer.generateThumbnail(input, Png, buffer);
        CHECK_FALSE(buffer.empty());
    }

    SECTION("CreateThumbInvalidFile")
    {
        std::vector<uint8_t> buffer;
        CHECK_THROWS_AS(videoThumbnailer.generateThumbnail("invalidfile.mpg", Png, buffer), std::logic_error);
    }

    SECTION("CreateHistogramBlackFrame")
    {
        std::fill(frame.frameData.begin(), frame.frameData.end(), 0);
        utils::generateHistogram(frame, histogram);

        CHECK(100 == histogram.r[0]);
        CHECK(100 == histogram.g[0]);
        CHECK(100 == histogram.b[0]);

        for (int i = 1; i < 255; ++i) {
            CHECK(0 == histogram.r[i]);
            CHECK(0 == histogram.g[i]);
            CHECK(0 == histogram.b[i]);
        }
    }

    SECTION("CreateHistogramWhiteFrame")
    {
        std::fill(frame.frameData.begin(), frame.frameData.end(), 255);
        utils::generateHistogram(frame, histogram);

        CHECK(100 == histogram.r[255]);
        CHECK(100 == histogram.g[255]);
        CHECK(100 == histogram.b[255]);

        for (int i = 0; i < 254; ++i) {
            CHECK(0 == histogram.r[i]);
            CHECK(0 == histogram.g[i]);
            CHECK(0 == histogram.b[i]);
        }
    }
}

}
