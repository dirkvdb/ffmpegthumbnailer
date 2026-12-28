//    Copyright (C) 2010 Dirk Vanden Boer <dirk.vdb@gmail.com>
//
//    This program is free software; you can redistribute it and/or modify
//    it under the terms of the GNU General Public License as published by
//    the Free Software Foundation; either version 2 of the License, or
//    (at your option) any later version.
//
//    This program is distributed in the hope that it will be useful,
//    but WITHOUT ANY WARRANTY; without even the implied warranty of
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//    GNU General Public License for more details.
//
//    You should have received a copy of the GNU General Public License
//    along with this program; if not, write to the Free Software
//    Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA

#ifndef MOVIEDECODER_H
#define MOVIEDECODER_H

#include <cstdint>
#include <string>
#include <string_view>

struct AVFilterGraph;
struct AVFilterContext;
struct AVFormatContext;
struct AVCodecContext;
struct AVCodec;
struct AVStream;
struct AVFrame;
struct AVPacket;
struct AVRational;

namespace ffmpegthumbnailer {

struct VideoFrame;

class MovieDecoder
{
public:
    MovieDecoder(AVFormatContext* pavContext = nullptr);
    ~MovieDecoder();

    std::string getCodec() const;
    void seek(int timeInSeconds, bool accurate);
    void decodeVideoFrame();
    void getScaledVideoFrame(const std::string& scaledSize, bool maintainAspectRatio, VideoFrame& videoFrame);

    int getWidth() const;
    int getHeight() const;
    int getDuration() const;

    void setAllowedProtocols(std::string_view protocols);
    void initialize(const std::string& filename, bool preferEmbeddedMetadata);
    void destroy();

    bool embeddedMetaDataIsAvailable() const;

private:
    int32_t findPreferredVideoStream(bool preferEmbeddedMetadata);

    enum class ToneMapping
    {
        None,
        Cpu,
        DolbyVision
    };

    void initializeVideo(bool preferEmbeddedMetadata);
    void initializeFilterGraph(const AVRational& timeBase, const std::string& size, bool maintainAspectRatio, ToneMapping toneMapping);
    void filterVideoFrame(const std::string& size, bool maintainAspectRatio, VideoFrame& videoFrame, ToneMapping toneMapping);
    AVFilterContext* appendFilter(AVFilterContext* previous, const char* filterName, const char* name, const std::string& args);
    AVFilterContext* appendToneMappingFilters(AVFilterContext* previous, ToneMapping toneMapping);
    bool needsDeinterlacing() const;

    bool tryFilterDolbyVisionFrame(const std::string& size, bool maintainAspectRatio, VideoFrame& videoFrame);
    std::string createDolbyVisionSourceArgs() const;
    AVFilterContext* appendDolbyVisionFilter(AVFilterContext* previous);
    void drainDolbyVisionFilter();

    bool getVideoPacket();
    int32_t getStreamRotation(bool& mirrored) const;
    std::string createScaleString(const std::string& size, bool maintainAspectRatio);

    void checkRc(int ret, const std::string& message) const;

private:
    int m_VideoStream;
    AVFormatContext* m_pFormatContext;
    AVCodecContext* m_pVideoCodecContext;
    const AVCodec* m_pVideoCodec;
    AVFilterGraph* m_pFilterGraph;
    AVFilterContext* m_pFilterSource;
    AVFilterContext* m_pFilterSink;
    AVStream* m_pVideoStream;
    AVFrame* m_pFrame;
    AVPacket* m_pPacket;
    bool m_FormatContextWasGiven;
    bool m_AllowSeek;
    bool m_UseEmbeddedData;
    bool m_DolbyVisionFilterFailed = false;
    std::string m_AllowedProtocols = "ALL";
};

}

#endif
