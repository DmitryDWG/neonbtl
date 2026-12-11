/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// VideoRecorder.h -- NEONBTL-NG: video + audio recording to MP4 (H.264 + AAC) with Windows Media Foundation (Sink Writer,
// the encoders that come with Windows; a hardware H.264 MFT when allowed and available, otherwise the software one).
// Used by the GUI (Emulator.cpp) and the headless bench (emulation-ng/headless/main.cpp). See docs/ai/research/emu-record.md.
//
// Time is the EMULATED time: exactly 50 frames/s, the audio clock is the sample count (48 kHz). The emulation thread calls
//   AddAudio() for every sample of the sound path (the same samples as waveOut / --wav),
//   after every emulated frame: if (WantFrame()) { render into AcquireFrame(); SubmitFrame(); }   (also once right after Start)
// Video frame n (pts n * 20 ms) is the screen at the moment n * 20 ms of the recording (the state captured at the start of
// that 20 ms interval); audio sample k has pts k / 48000 s. A frame is held until the next capture, so the file ends with
// the same length of video and audio (difference < 10 ms). If emulation stops in the middle of a frame (breakpoint), the
// frame index follows the audio clock, so the picture stays in sync.
// Encoding runs in its own thread behind a bounded queue of frame buffers. When the queue is full the emulation thread WAITS
// (frames are never dropped); the number of waits is reported (status bar / bench log).
// Without Media Foundation (Windows "N" editions without the Media Feature Pack) Start() fails with a message (the DLLs
// are loaded at run time, the program itself starts as before).

#pragma once

#include <string>
#include <vector>
#include <cstdint>

struct VideoRecorderOptions
{
    int      width = 832;          // frame size (even numbers)
    int      height = 600;
    bool     bottomUp = true;      // pixel rows bottom-up, as the GUI DIB (ScreenView.cpp, Emulator_PrepareScreenRGB32)
    unsigned videoKbps = 5000;     // H.264 average bitrate, kbit/s
    unsigned audioKbps = 192;      // AAC bitrate, kbit/s: 96, 128, 160 or 192 (other values -> the nearest)
    bool     allowHardware = true; // let the Sink Writer use a hardware H.264 encoder (falls back to the software one)
    size_t   queueBytes = 96u << 20;  // memory for the frame queue (4..100 frames)
};

class CVideoRecorder
{
public:
    static const int FPS = 50;
    static const int AUDIO_RATE = 48000;
    static const int SAMPLES_PER_FRAME = AUDIO_RATE / FPS;  // 960

    CVideoRecorder();
    ~CVideoRecorder();

    bool Start(const wchar_t* path, const VideoRecorderOptions& opt, std::string* error);
    // Finishes the file (waits for the encoder). Returns false if the recording failed; error text in *error.
    bool Stop(std::string* error = nullptr);
    bool IsRecording() const { return m_recording; }

    // --- emulation thread ---
    inline void AddAudio(uint16_t l, uint16_t r)  // signed 16-bit samples passed as unsigned short (SOUNDGENCALLBACK)
    {
        if (!m_recording) return;
        m_audio.push_back((int16_t)l);
        m_audio.push_back((int16_t)r);
        m_audioTotal++;
    }
    bool      WantFrame() const;   // a new video frame is due (call after every emulated frame)
    uint32_t* AcquireFrame();      // width * height pixels 0x00RRGGBB (blocks while the queue is full)
    void      SubmitFrame();

    // --- status ---
    double      GetSeconds() const;          // recorded length, emulated seconds
    uint64_t    GetFrames() const;           // video frames so far
    uint64_t    GetWaitCount() const;        // times the emulation waited for the encoder (queue full)
    double      GetWaitSeconds() const;      // total wall time of these waits
    bool        Failed() const;              // the encoder reported an error (recording should be stopped)
    std::string GetEncoderInfo() const;      // "H.264 hardware" / "H.264 software", AAC bitrate
    const std::wstring& GetPath() const { return m_path; }

private:
    struct Impl;
    Impl*                m;
    bool                 m_recording;
    std::vector<int16_t> m_audio;       // samples (L, R) since the last frame handed to the encoder
    uint64_t             m_audioTotal;  // audio frames (L+R pairs) since Start
    std::wstring         m_path;

    CVideoRecorder(const CVideoRecorder&);
    CVideoRecorder& operator=(const CVideoRecorder&);
};
