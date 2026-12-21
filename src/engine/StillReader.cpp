/*
 * Copyright 2026, air/OS contributors.
 * Distributed under the terms of the MIT License.
 */

#include "StillReader.h"


namespace airtime {

StillReader::~StillReader()
{
	av_packet_free(&fPacket);
	avcodec_free_context(&fDecoder);
	avformat_close_input(&fFormat);
}


bool
StillReader::Open(const char* path, int stream, std::function<bool()> stop)
{
	fStop = std::move(stop);
	fFormat = avformat_alloc_context();
	if (fFormat == NULL)
		return false;
	fFormat->interrupt_callback.opaque = this;
	fFormat->interrupt_callback.callback = [](void* cookie) -> int {
		return static_cast<StillReader*>(cookie)->fStop();
	};
	if (avformat_open_input(&fFormat, path, NULL, NULL) < 0
		|| avformat_find_stream_info(fFormat, NULL) < 0
		|| stream < 0 || stream >= (int)fFormat->nb_streams)
		return false;
	fStream = stream;
	AVStream* video = fFormat->streams[stream];
	const AVCodec* codec = avcodec_find_decoder(video->codecpar->codec_id);
	if (codec == NULL || codec->type != AVMEDIA_TYPE_VIDEO)
		return false;
	fDecoder = avcodec_alloc_context3(codec);
	fPacket = av_packet_alloc();
	if (fDecoder == NULL || fPacket == NULL
		|| avcodec_parameters_to_context(fDecoder, video->codecpar) < 0)
		return false;
	fDecoder->pkt_timebase = video->time_base;
	fDecoder->thread_count = 1;
	return avcodec_open2(fDecoder, codec, NULL) >= 0;
}


VideoFramePtr
StillReader::Read(bigtime_t time,
	const std::function<bool(const VideoFramePtr&)>& preview)
{
	if (fDecoder == NULL || !avcodec_is_open(fDecoder) || fStop())
		return {};
	bigtime_t start = fFormat->start_time == AV_NOPTS_VALUE
		? 0 : fFormat->start_time;
	AVRational base = fFormat->streams[fStream]->time_base;
	if (av_seek_frame(fFormat, fStream, from_micros(time + start, base),
			AVSEEK_FLAG_BACKWARD) < 0)
		return {};
	avcodec_flush_buffers(fDecoder);
	VideoFramePtr best;
	bool draining = false;
	while (!fStop()) {
		auto frame = std::make_shared<VideoFrame>();
		int result = avcodec_receive_frame(fDecoder, frame->frame);
		if (result == AVERROR(EAGAIN) && !draining) {
			do {
				av_packet_unref(fPacket);
				if (fStop())
					return {};
				if (av_read_frame(fFormat, fPacket) < 0) {
					draining = true;
					break;
				}
			} while (fPacket->stream_index != fStream);
			result = avcodec_send_packet(fDecoder, draining ? NULL : fPacket);
			av_packet_unref(fPacket);
			if (result < 0)
				return {};
			continue;
		}
		if (result < 0)
			return result == AVERROR_EOF ? best : nullptr;
		int64 stamp = frame->frame->best_effort_timestamp;
		if (stamp == AV_NOPTS_VALUE)
			return preview ? frame : nullptr;
		frame->pts = to_micros(stamp, base) - start;
		if (frame->pts >= time)
			return frame->pts == time || !best ? frame : best;
		if (!best && preview && !preview(frame))
			return {};
		best = frame;
	}
	return {};
}

} // namespace airtime
