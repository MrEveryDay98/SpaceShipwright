#include "SuperMetroidMusic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <tuple>

#include <spdlog/spdlog.h>

#include <Snes_Spc.h>

void (*gSpcDspWriteHook)(int time, int addr, int data) = nullptr;

namespace SuperMetroidMusic {

static constexpr size_t SPC_RAM_SIZE = 0x10000;
static constexpr size_t SPC_FILE_DSP = 0x10100;
static constexpr int DSP_REGISTER_COUNT = 0x80;

static constexpr int CHUNK_SAMPLES = 512;
static constexpr int CHUNK_CLOCKS = CHUNK_SAMPLES * Snes_Spc::clocks_per_sample;
static constexpr int64_t CLOCK_RATE = Snes_Spc::clock_rate;
static constexpr int64_t WARMUP_CLOCKS = CLOCK_RATE / 4;
static constexpr int64_t MAX_TRACE_CLOCKS = CLOCK_RATE * 240;
// A song that stops playing notes for this long has ended.
static constexpr int64_t SONG_END_CLOCKS = CLOCK_RATE * 15;
// The engine sets a voice's volume just after keying it on.
static constexpr int64_t VOLUME_SETTLE_CLOCKS = CLOCK_RATE / 60;
static constexpr int64_t LOOP_CHECK_MARGIN_CLOCKS = CLOCK_RATE * 2;
static constexpr int64_t LOOP_MIN_CLOCKS = CLOCK_RATE * 2;
static constexpr size_t LOOP_MIN_NOTES = 8;

static constexpr int DSP_VOICE_COUNT = 8;
static constexpr int DSP_VOL_L = 0x0;
static constexpr int DSP_VOL_R = 0x1;
static constexpr int DSP_PITCH_L = 0x2;
static constexpr int DSP_PITCH_H = 0x3;
static constexpr int DSP_SRCN = 0x4;
static constexpr int DSP_ADSR1 = 0x5;
static constexpr int DSP_ADSR2 = 0x6;
static constexpr int DSP_GAIN = 0x7;
static constexpr int DSP_KON = 0x4C;
static constexpr int DSP_KOFF = 0x5C;
static constexpr int DSP_DIR = 0x5D;
static constexpr uint16_t DSP_PITCH_MASK = 0x3FFF;
static constexpr double DSP_NATIVE_PITCH = 0x1000;
static constexpr double DSP_SAMPLE_RATE = Snes_Spc::sample_rate;
static constexpr size_t BRR_BLOCK_BYTES = 9;
static constexpr size_t BRR_BLOCK_SAMPLES = 16;
static constexpr size_t BRR_MAX_BLOCKS = 0x1000;

// The engine's pitch for middle C with an instrument tuning of 1.0: its note table's C, shifted to octave 4.
static constexpr double NSPC_MIDDLE_C_PITCH = 0x085F / 8.0;
static constexpr int MIDI_MIDDLE_C = 60;
// OoT's note 0 is A0.
static constexpr int MIDI_NOTE_A0 = 21;
static constexpr int OOT_NOTE_MAX = 0x3F;

static constexpr int SEQ_BPM = 120;
static constexpr double SEQ_TICKS_PER_SECOND = SEQ_BPM * 48 / 60.0;
static constexpr double CLOCKS_PER_TICK = CLOCK_RATE / SEQ_TICKS_PER_SECOND;
static constexpr uint16_t SEQ_MAX_DELAY = 0x7FFF;
static constexpr uint8_t SEQ_VOLUME = 0x7F;
static constexpr uint8_t CHANNEL_VOLUME = 0x6E;
static constexpr uint8_t MAX_VELOCITY = 0x7F;
static constexpr uint8_t CENTER_PAN = 0x40;

// Soundfont 0x20 (Ganondorf Battle), which the community's Super Metroid Crateria sequences use. Its programs by the
// parts they play there: 13 Crateria's low pulse, 10 and 11 its mid lines, 4 Landing Site's high melody, 2 its lead.
static constexpr uint8_t PROGRAM_LOW_PULSE = 13;
static constexpr uint8_t PROGRAM_MID_LINE = 11;
static constexpr uint8_t PROGRAM_MID_ACCENT = 10;
static constexpr uint8_t PROGRAM_HIGH_MELODY = 4;
static constexpr uint8_t PROGRAM_LEAD = 2;
static constexpr uint8_t PROGRAM_DRUMS = 0x7F;
static constexpr int LOW_MAX_MIDI = 48;
static constexpr int MID_MAX_MIDI = 67;
static constexpr int PROGRAM_LOWEST_MIDI = 24;
static constexpr int PROGRAM_HIGHEST_MIDI = 96;

typedef struct SampleVoicing {
    uint8_t srcn;
    uint8_t program;
} SampleVoicing;

// The intro's pitched samples, matched to the parts they play.
static constexpr std::array<SampleVoicing, 5> INTRO_SAMPLE_VOICINGS = { {
    { 0x18, PROGRAM_LOW_PULSE },
    { 0x1F, PROGRAM_MID_LINE },
    { 0x0B, PROGRAM_MID_ACCENT },
    { 0x1B, PROGRAM_HIGH_MELODY },
    { 0x24, PROGRAM_LEAD },
} };
static constexpr int DRUM_KICK = 8;
static constexpr int DRUM_SNARE = 18;
static constexpr int DRUM_CRASH = 26;
static constexpr double CRASH_MIN_SECONDS = 0.6;
static constexpr int KICK_MAX_MIDI = 50;

typedef struct DspWrite {
    int64_t clock;
    uint8_t addr;
    uint8_t data;
} DspWrite;

typedef std::tuple<uint8_t, uint8_t, uint8_t, uint8_t> InstrumentKey;

typedef struct TracedNote {
    int voice;
    int64_t start;
    int64_t end;
    InstrumentKey instrument;
    uint16_t pitch;
    int volume;
    int pan;
} TracedNote;

typedef struct Trace {
    std::vector<TracedNote> notes;
    std::vector<uint8_t> ram;
    uint8_t directoryPage;
    int64_t endClock;
} Trace;

typedef struct Voicing {
    uint8_t program;
    bool drum;
    int drumNote;
    int lowestMidi;
    int highestMidi;
} Voicing;

typedef struct SeqNote {
    int64_t startTick;
    int64_t endTick;
    uint8_t program;
    int value; // MIDI note, or the drum for a drum
    bool drum;
    uint8_t velocity;
    int pan;
} SeqNote;

static std::vector<DspWrite> sWrites;
static int64_t sFrameStart = 0;

static void RecordDspWrite(int time, int addr, int data) {
    sWrites.push_back({ sFrameStart + time, static_cast<uint8_t>(addr), static_cast<uint8_t>(data) });
}

[[nodiscard]] static int VoiceRegister(int voice, int reg) {
    return voice * 0x10 + reg;
}

static void ReadVolume(const std::array<uint8_t, DSP_REGISTER_COUNT>& regs, TracedNote& note) {
    const int left = std::abs(static_cast<int8_t>(regs.at(VoiceRegister(note.voice, DSP_VOL_L))));
    const int right = std::abs(static_cast<int8_t>(regs.at(VoiceRegister(note.voice, DSP_VOL_R))));
    note.volume = left + right;
    note.pan = (note.volume > 0) ? static_cast<int>(std::lround(127.0 * right / note.volume)) : CENTER_PAN;
}

[[nodiscard]] static std::vector<TracedNote> NotesFromWrites(std::array<uint8_t, DSP_REGISTER_COUNT>& regs,
                                                             int64_t endClock) {
    std::vector<TracedNote> notes;
    std::array<std::optional<TracedNote>, DSP_VOICE_COUNT> active;
    const auto finish = [&notes, &active](int voice, int64_t clock) {
        std::optional<TracedNote>& note = active.at(voice);
        if (note.has_value() && (clock > note->start) && (note->volume > 0) && (note->pitch > 0)) {
            note->end = clock;
            notes.push_back(*note);
        }
        note.reset();
    };

    for (const DspWrite& write : sWrites) {
        if (write.addr >= DSP_REGISTER_COUNT) {
            continue;
        }
        regs.at(write.addr) = write.data;
        const int voice = (write.addr >> 4) & 7;
        const int reg = write.addr & 0x0F;

        if ((reg <= DSP_VOL_R) && active.at(voice).has_value() &&
            (write.clock - active.at(voice)->start <= VOLUME_SETTLE_CLOCKS)) {
            ReadVolume(regs, *active.at(voice));
        }

        if ((write.addr != DSP_KON) && (write.addr != DSP_KOFF)) {
            continue;
        }
        for (int v = 0; v < DSP_VOICE_COUNT; v++) {
            if ((write.data & (1 << v)) == 0) {
                continue;
            }
            finish(v, write.clock);
            if (write.addr == DSP_KON) {
                TracedNote note = {};
                note.voice = v;
                note.start = write.clock;
                note.instrument = { regs.at(VoiceRegister(v, DSP_SRCN)), regs.at(VoiceRegister(v, DSP_ADSR1)),
                                    regs.at(VoiceRegister(v, DSP_ADSR2)), regs.at(VoiceRegister(v, DSP_GAIN)) };
                note.pitch = static_cast<uint16_t>(
                    (regs.at(VoiceRegister(v, DSP_PITCH_L)) | (regs.at(VoiceRegister(v, DSP_PITCH_H)) << 8)) &
                    DSP_PITCH_MASK);
                ReadVolume(regs, note);
                active.at(v) = note;
            }
        }
    }
    for (int v = 0; v < DSP_VOICE_COUNT; v++) {
        finish(v, endClock);
    }

    std::stable_sort(notes.begin(), notes.end(), [](const TracedNote& a, const TracedNote& b) {
        return std::tie(a.start, a.voice) < std::tie(b.start, b.voice);
    });
    return notes;
}

// Plays the track until it stops or loops long enough, recording every DSP write.
[[nodiscard]] static std::optional<Trace> TraceTrack(const std::vector<uint8_t>& spcImage, uint8_t track) {
    auto spc = std::make_unique<Snes_Spc>();
    if ((spc->init() != nullptr) || (spc->load_spc(spcImage.data(), static_cast<long>(spcImage.size())) != nullptr)) {
        SPDLOG_ERROR("The SPC emulator could not load the Super Metroid sound engine");
        return std::nullopt;
    }

    std::array<Snes_Spc::sample_t, CHUNK_SAMPLES* 2> output = {};
    const auto runChunk = [&spc, &output]() {
        spc->set_output(output.data(), static_cast<int>(output.size()));
        spc->end_frame(CHUNK_CLOCKS);
        sFrameStart += CHUNK_CLOCKS;
    };

    // The engine sets up the DSP (its sample directory among it) while it boots, so that is recorded too, before 0.
    sWrites.clear();
    sFrameStart = -WARMUP_CLOCKS;
    gSpcDspWriteHook = RecordDspWrite;
    while (sFrameStart < 0) {
        runChunk();
    }
    spc->write_port(0, 0, track);

    int64_t lastKeyOn = -1;
    size_t scanned = 0;
    while (sFrameStart < MAX_TRACE_CLOCKS) {
        runChunk();
        for (; scanned < sWrites.size(); scanned++) {
            if ((sWrites[scanned].addr == DSP_KON) && (sWrites[scanned].data != 0)) {
                lastKeyOn = sWrites[scanned].clock;
            }
        }
        if (sFrameStart - std::max<int64_t>(lastKeyOn, 0) > SONG_END_CLOCKS) {
            break;
        }
    }
    gSpcDspWriteHook = nullptr;

    std::array<uint8_t, DSP_REGISTER_COUNT> regs = {};
    std::copy_n(spcImage.begin() + SPC_FILE_DSP, DSP_REGISTER_COUNT, regs.begin());
    Trace trace;
    trace.endClock = sFrameStart;
    trace.notes = NotesFromWrites(regs, trace.endClock);
    trace.directoryPage = regs.at(DSP_DIR);
    trace.ram.assign(spc->smp_ram(), spc->smp_ram() + SPC_RAM_SIZE);
    sWrites.clear();
    sWrites.shrink_to_fit();

    if (trace.notes.empty()) {
        SPDLOG_ERROR("Super Metroid track {:02X} played no notes", track);
        return std::nullopt;
    }
    return trace;
}

typedef struct SampleInfo {
    bool loops;
    size_t samples;
} SampleInfo;

[[nodiscard]] static SampleInfo ReadSample(const Trace& trace, uint8_t srcn) {
    const size_t entry = trace.directoryPage * 0x100 + srcn * 4;
    const size_t start = trace.ram.at(entry & 0xFFFF) | (trace.ram.at((entry + 1) & 0xFFFF) << 8);
    for (size_t block = 0; block < BRR_MAX_BLOCKS; block++) {
        const uint8_t header = trace.ram.at((start + block * BRR_BLOCK_BYTES) & 0xFFFF);
        if ((header & 1) != 0) {
            return { (header & 2) != 0, (block + 1) * BRR_BLOCK_SAMPLES };
        }
    }
    return { true, BRR_MAX_BLOCKS * BRR_BLOCK_SAMPLES };
}

// The engine's instrument records start with the four bytes it copies to the voice, followed by the tuning.
[[nodiscard]] static std::set<uint16_t> FindTunings(const Trace& trace, const InstrumentKey& key, size_t matchBytes) {
    const std::array<uint8_t, 4> bytes = { std::get<0>(key), std::get<1>(key), std::get<2>(key), std::get<3>(key) };
    std::set<uint16_t> tunings;
    for (size_t i = 0; i + 6 <= SPC_RAM_SIZE; i++) {
        if (std::equal(bytes.begin(), bytes.begin() + matchBytes, trace.ram.begin() + i)) {
            const uint16_t tuning = static_cast<uint16_t>((trace.ram[i + 4] << 8) | trace.ram[i + 5]);
            if (tuning != 0) {
                tunings.insert(tuning);
            }
        }
    }
    return tunings;
}

[[nodiscard]] static double Semitones(uint16_t pitch, double tuning) {
    return 12.0 * std::log2(pitch / tuning / NSPC_MIDDLE_C_PITCH);
}

// The circular mean of how far the notes fall from whole semitones, in (-0.5, 0.5].
[[nodiscard]] static double MeanDetune(const std::vector<double>& semitones) {
    double sine = 0.0;
    double cosine = 0.0;
    for (const double value : semitones) {
        const double angle = 2.0 * std::numbers::pi * (value - std::round(value));
        sine += std::sin(angle);
        cosine += std::cos(angle);
    }
    return std::atan2(sine, cosine) / (2.0 * std::numbers::pi);
}

[[nodiscard]] static double CircularDistance(double a, double b) {
    const double difference = std::abs(a - b);
    return std::min(difference, 1.0 - difference);
}

typedef struct InstrumentNotes {
    std::vector<size_t> notes;
    std::set<uint16_t> tunings;
    double tuning = 1.0;
    bool tuned = false;
    double detune = 0.0;
} InstrumentNotes;

// Recovers each note as the song wrote it, from the pitch and the instrument's tuning found in the engine's RAM.
[[nodiscard]] static std::vector<int> NotesAsMidi(const Trace& trace,
                                                  std::map<InstrumentKey, InstrumentNotes>& instruments) {
    for (size_t i = 0; i < trace.notes.size(); i++) {
        instruments[trace.notes[i].instrument].notes.push_back(i);
    }

    std::vector<double> certain;
    for (auto& [key, instrument] : instruments) {
        instrument.tunings = FindTunings(trace, key, 4);
        if (instrument.tunings.empty()) {
            instrument.tunings = FindTunings(trace, key, 3);
        }
        if (instrument.tunings.size() == 1) {
            for (const size_t i : instrument.notes) {
                certain.push_back(Semitones(trace.notes[i].pitch, *instrument.tunings.begin() / 256.0));
            }
        }
    }
    const double tableDetune = certain.empty() ? 0.0 : MeanDetune(certain);

    std::vector<int> midi(trace.notes.size(), MIDI_MIDDLE_C);
    for (auto& [key, instrument] : instruments) {
        double bestDistance = 1.0;
        for (const uint16_t candidate : instrument.tunings) {
            std::vector<double> semitones;
            for (const size_t i : instrument.notes) {
                semitones.push_back(Semitones(trace.notes[i].pitch, candidate / 256.0));
            }
            const double detune = MeanDetune(semitones);
            if (CircularDistance(detune, tableDetune) < bestDistance) {
                bestDistance = CircularDistance(detune, tableDetune);
                instrument.tuning = candidate / 256.0;
                instrument.detune = detune;
                instrument.tuned = true;
            }
        }
        if (!instrument.tuned) {
            std::vector<double> semitones;
            for (const size_t i : instrument.notes) {
                semitones.push_back(Semitones(trace.notes[i].pitch, 1.0));
            }
            instrument.detune = MeanDetune(semitones);
        }

        const double offset = instrument.tuned ? tableDetune : instrument.detune;
        for (const size_t i : instrument.notes) {
            midi[i] = MIDI_MIDDLE_C +
                      static_cast<int>(std::lround(Semitones(trace.notes[i].pitch, instrument.tuning) - offset));
        }
    }
    return midi;
}

[[nodiscard]] static Voicing ChooseVoicing(const Trace& trace, const InstrumentKey& key,
                                           const InstrumentNotes& instrument, const std::vector<int>& midi) {
    std::vector<int> pitches;
    for (const size_t i : instrument.notes) {
        pitches.push_back(midi[i]);
    }
    std::sort(pitches.begin(), pitches.end());
    const int median = pitches[pitches.size() / 2];
    const size_t distinct = std::set<int>(pitches.begin(), pitches.end()).size();
    const SampleInfo sample = ReadSample(trace, std::get<0>(key));

    if (!sample.loops && (distinct <= 2)) {
        const uint16_t pitch = trace.notes[instrument.notes.front()].pitch;
        const double sampleSeconds = sample.samples / (DSP_SAMPLE_RATE * pitch / DSP_NATIVE_PITCH);
        const int drum =
            (sampleSeconds >= CRASH_MIN_SECONDS) ? DRUM_CRASH : ((median <= KICK_MAX_MIDI) ? DRUM_KICK : DRUM_SNARE);
        return { PROGRAM_DRUMS, true, drum, 0, 0 };
    }

    uint8_t program = (median < LOW_MAX_MIDI)   ? PROGRAM_LOW_PULSE
                      : (median < MID_MAX_MIDI) ? PROGRAM_MID_LINE
                                                : PROGRAM_HIGH_MELODY;
    const auto known = std::find_if(INTRO_SAMPLE_VOICINGS.begin(), INTRO_SAMPLE_VOICINGS.end(),
                                    [&key](const SampleVoicing& voicing) { return voicing.srcn == std::get<0>(key); });
    if (known != INTRO_SAMPLE_VOICINGS.end()) {
        program = known->program;
    }
    return { program, false, 0, PROGRAM_LOWEST_MIDI, PROGRAM_HIGHEST_MIDI };
}

typedef struct SongLoop {
    int64_t start;
    int64_t length;
} SongLoop;

[[nodiscard]] static bool SameNote(const TracedNote& a, const TracedNote& b) {
    return (a.voice == b.voice) && (a.instrument == b.instrument) && (a.pitch == b.pitch);
}

// The earliest point from which the notes repeat until the trace ends.
[[nodiscard]] static std::optional<SongLoop> FindSongLoop(const Trace& trace) {
    const std::vector<TracedNote>& notes = trace.notes;
    const int64_t checkEnd = trace.endClock - LOOP_CHECK_MARGIN_CLOCKS;
    const int64_t tolerance = static_cast<int64_t>(CLOCKS_PER_TICK);
    for (size_t start = 0; start < notes.size(); start++) {
        for (size_t length = LOOP_MIN_NOTES; start + length * 2 <= notes.size(); length++) {
            if (!SameNote(notes[start], notes[start + length])) {
                continue;
            }
            const int64_t period = notes[start + length].start - notes[start].start;
            if (period < LOOP_MIN_CLOCKS) {
                continue;
            }
            bool repeats = true;
            for (size_t i = start; (i + length < notes.size()) && (notes[i + length].start < checkEnd); i++) {
                if (!SameNote(notes[i], notes[i + length]) ||
                    (std::abs(notes[i + length].start - notes[i].start - period) > tolerance)) {
                    repeats = false;
                    break;
                }
            }
            if (repeats) {
                return SongLoop{ notes[start].start, period };
            }
        }
    }
    return std::nullopt;
}

class SeqWriter {
  public:
    void U8(int value) {
        mData.push_back(static_cast<uint8_t>(value));
    }
    void U16(int value) {
        U8(value >> 8);
        U8(value & 0xFF);
    }
    void Delay(int64_t ticks) {
        const uint16_t value = static_cast<uint16_t>(std::clamp<int64_t>(ticks, 1, SEQ_MAX_DELAY));
        if (value < 0x80) {
            U8(value);
        } else {
            U8(0x80 | (value >> 8));
            U8(value & 0xFF);
        }
    }
    // Long waits are split, as one delay holds at most SEQ_MAX_DELAY ticks.
    void Wait(uint8_t command, int64_t ticks) {
        while (ticks > 0) {
            const int64_t chunk = std::min<int64_t>(ticks, SEQ_MAX_DELAY);
            U8(command);
            Delay(chunk);
            ticks -= chunk;
        }
    }
    [[nodiscard]] size_t Here() const {
        return mData.size();
    }
    void Patch16(size_t at, size_t value) {
        mData.at(at) = static_cast<uint8_t>(value >> 8);
        mData.at(at + 1) = static_cast<uint8_t>(value & 0xFF);
    }
    [[nodiscard]] const std::vector<uint8_t>& Data() const {
        return mData;
    }

  private:
    std::vector<uint8_t> mData;
};

static constexpr uint8_t SEQ_SET_CHANNELS = 0xD7;
static constexpr uint8_t SEQ_SET_VOLUME = 0xDB;
static constexpr uint8_t SEQ_SET_TEMPO = 0xDD;
static constexpr uint8_t SEQ_START_CHANNEL = 0x90;
static constexpr uint8_t SCRIPT_DELAY = 0xFD;
static constexpr uint8_t SCRIPT_JUMP = 0xFB;
static constexpr uint8_t SCRIPT_END = 0xFF;
static constexpr uint8_t CHANNEL_LARGE_NOTES = 0xC4;
static constexpr uint8_t CHANNEL_SET_INSTRUMENT = 0xC1;
static constexpr uint8_t CHANNEL_SET_VOLUME = 0xDF;
static constexpr uint8_t CHANNEL_SET_PAN = 0xDD;
static constexpr uint8_t CHANNEL_START_LAYER = 0x88;
static constexpr uint8_t LAYER_REST = 0xC0;
static constexpr uint8_t LAYER_TRANSPOSE = 0xC2;
static constexpr uint8_t LAYER_SET_INSTRUMENT = 0xC6;
static constexpr uint8_t LAYER_NOTE = 0x40;

typedef struct Segment {
    int64_t length;
    std::array<std::vector<SeqNote>, DSP_VOICE_COUNT> voices;
    std::array<size_t, DSP_VOICE_COUNT> startPatch;
} Segment;

static void WriteLayer(SeqWriter& seq, const std::vector<SeqNote>& notes) {
    int64_t cursor = 0;
    uint8_t program = notes.front().program;
    int transpose = 0;
    for (const SeqNote& note : notes) {
        if (note.startTick > cursor) {
            seq.Wait(LAYER_REST, note.startTick - cursor);
        }
        if (note.program != program) {
            seq.U8(LAYER_SET_INSTRUMENT);
            seq.U8(note.program);
            program = note.program;
        }
        int value = note.drum ? note.value : (note.value - MIDI_NOTE_A0);
        const int wantedTranspose = (value > OOT_NOTE_MAX) ? ((value - OOT_NOTE_MAX + 11) / 12) * 12 : 0;
        if (wantedTranspose != transpose) {
            seq.U8(LAYER_TRANSPOSE);
            seq.U8(wantedTranspose);
            transpose = wantedTranspose;
        }
        value -= transpose;
        const int64_t length = std::min<int64_t>(note.endTick - note.startTick, SEQ_MAX_DELAY);
        seq.U8(LAYER_NOTE | std::clamp(value, 0, OOT_NOTE_MAX));
        seq.Delay(length);
        seq.U8(note.velocity);
        cursor = note.startTick + length;
    }
    seq.U8(SCRIPT_END);
}

static void WriteChannel(SeqWriter& seq, const Segment& segment, int voice) {
    const std::vector<SeqNote>& notes = segment.voices.at(voice);
    int panTotal = 0;
    for (const SeqNote& note : notes) {
        panTotal += note.pan;
    }

    seq.U8(CHANNEL_LARGE_NOTES);
    seq.U8(CHANNEL_SET_INSTRUMENT);
    seq.U8(notes.front().program);
    seq.U8(CHANNEL_SET_VOLUME);
    seq.U8(CHANNEL_VOLUME);
    seq.U8(CHANNEL_SET_PAN);
    seq.U8(panTotal / static_cast<int>(notes.size()));
    seq.U8(CHANNEL_START_LAYER);
    const size_t layerPatch = seq.Here();
    seq.U16(0);
    seq.Wait(SCRIPT_DELAY, segment.length);
    seq.U8(SCRIPT_END);

    seq.Patch16(layerPatch, seq.Here());
    WriteLayer(seq, notes);
}

// Plays each segment's channels in turn; the last one repeats when the song loops.
[[nodiscard]] static std::vector<uint8_t> EncodeSequence(std::vector<Segment>& segments, bool loops) {
    uint16_t channelMask = 0;
    for (const Segment& segment : segments) {
        for (int v = 0; v < DSP_VOICE_COUNT; v++) {
            if (!segment.voices.at(v).empty()) {
                channelMask |= 1 << v;
            }
        }
    }

    SeqWriter seq;
    seq.U8(SEQ_SET_CHANNELS);
    seq.U16(channelMask);
    seq.U8(SEQ_SET_VOLUME);
    seq.U8(SEQ_VOLUME);
    seq.U8(SEQ_SET_TEMPO);
    seq.U8(SEQ_BPM);

    size_t loopStart = 0;
    for (Segment& segment : segments) {
        loopStart = seq.Here();
        for (int v = 0; v < DSP_VOICE_COUNT; v++) {
            if (!segment.voices.at(v).empty()) {
                seq.U8(SEQ_START_CHANNEL | v);
                segment.startPatch.at(v) = seq.Here();
                seq.U16(0);
            }
        }
        seq.Wait(SCRIPT_DELAY, segment.length);
    }
    if (loops) {
        seq.U8(SCRIPT_JUMP);
        seq.U16(static_cast<int>(loopStart));
    } else {
        seq.U8(SCRIPT_END);
    }

    for (const Segment& segment : segments) {
        for (int v = 0; v < DSP_VOICE_COUNT; v++) {
            if (!segment.voices.at(v).empty()) {
                seq.Patch16(segment.startPatch.at(v), seq.Here());
                WriteChannel(seq, segment, v);
            }
        }
    }
    return seq.Data();
}

[[nodiscard]] static int FitToRange(int midi, const Voicing& voicing) {
    while (midi < voicing.lowestMidi) {
        midi += 12;
    }
    while (midi > voicing.highestMidi) {
        midi -= 12;
    }
    return midi;
}

std::optional<std::vector<uint8_t>> ConvertSong(const std::vector<uint8_t>& spcImage, uint8_t track) {
    const std::optional<Trace> trace = TraceTrack(spcImage, track);
    if (!trace.has_value()) {
        return std::nullopt;
    }

    std::map<InstrumentKey, InstrumentNotes> instruments;
    const std::vector<int> midi = NotesAsMidi(*trace, instruments);
    std::map<InstrumentKey, Voicing> voicings;
    for (const auto& [key, instrument] : instruments) {
        const Voicing voicing = ChooseVoicing(*trace, key, instrument, midi);
        voicings.emplace(key, voicing);
        const auto [low, high] = std::minmax_element(instrument.notes.begin(), instrument.notes.end(),
                                                     [&midi](size_t a, size_t b) { return midi[a] < midi[b]; });
        SPDLOG_INFO("Super Metroid instrument {:02X} {:02X}{:02X}{:02X}: {} notes, MIDI {}-{}, tuning {:.3f}{}, "
                    "loops {} -> {} {}",
                    std::get<0>(key), std::get<1>(key), std::get<2>(key), std::get<3>(key), instrument.notes.size(),
                    midi[*low], midi[*high], instrument.tuning, instrument.tuned ? "" : " (not found)",
                    ReadSample(*trace, std::get<0>(key)).loops, voicing.drum ? "drum" : "program",
                    voicing.drum ? voicing.drumNote : voicing.program);
    }

    int maxVolume = 1;
    for (const TracedNote& note : trace->notes) {
        maxVolume = std::max(maxVolume, note.volume);
    }

    const int64_t origin = trace->notes.front().start;
    const auto toTick = [origin](int64_t clock) {
        return static_cast<int64_t>(std::llround((clock - origin) / CLOCKS_PER_TICK));
    };

    const std::optional<SongLoop> loop = FindSongLoop(*trace);
    std::vector<std::pair<int64_t, int64_t>> bounds;
    if (loop.has_value()) {
        if (toTick(loop->start) > 0) {
            bounds.emplace_back(origin, loop->start);
        }
        bounds.emplace_back(loop->start, loop->start + loop->length);
        SPDLOG_INFO("Super Metroid track {:02X} loops after {:.2f}s, every {:.2f}s", track,
                    static_cast<double>(loop->start - origin) / CLOCK_RATE,
                    static_cast<double>(loop->length) / CLOCK_RATE);
    } else {
        int64_t end = origin;
        for (const TracedNote& note : trace->notes) {
            end = std::max(end, note.end);
        }
        bounds.emplace_back(origin, end);
        SPDLOG_INFO("Super Metroid track {:02X} has no loop; it plays once for {:.2f}s", track,
                    static_cast<double>(end - origin) / CLOCK_RATE);
    }

    std::vector<Segment> segments;
    for (const auto& [startClock, endClock] : bounds) {
        Segment segment = {};
        const int64_t startTick = toTick(startClock);
        const int64_t endTick = toTick(endClock);
        segment.length = std::max<int64_t>(endTick - startTick, 1);
        for (size_t i = 0; i < trace->notes.size(); i++) {
            const TracedNote& traced = trace->notes[i];
            if ((traced.start < startClock) || (traced.start >= endClock)) {
                continue;
            }
            const Voicing& voicing = voicings.at(traced.instrument);
            SeqNote note = {};
            note.startTick = toTick(traced.start) - startTick;
            note.endTick = std::min(toTick(traced.end), endTick) - startTick;
            note.program = voicing.program;
            note.drum = voicing.drum;
            note.value = voicing.drum ? voicing.drumNote : FitToRange(midi[i], voicing);
            note.velocity = static_cast<uint8_t>(
                std::clamp<long>(std::lround(MAX_VELOCITY * std::sqrt(static_cast<double>(traced.volume) / maxVolume)),
                                 1, MAX_VELOCITY));
            note.pan = traced.pan;

            std::vector<SeqNote>& voice = segment.voices.at(traced.voice);
            if (!voice.empty() && (voice.back().endTick > note.startTick)) {
                voice.back().endTick = note.startTick;
                if (voice.back().endTick <= voice.back().startTick) {
                    voice.pop_back();
                }
            }
            if (note.endTick > note.startTick) {
                voice.push_back(note);
            }
        }
        segments.push_back(std::move(segment));
    }

    std::vector<uint8_t> sequence = EncodeSequence(segments, loop.has_value());
    SPDLOG_INFO("Converted Super Metroid track {:02X}: {} notes, {} bytes", track, trace->notes.size(),
                sequence.size());
    return sequence;
}

} // namespace SuperMetroidMusic
