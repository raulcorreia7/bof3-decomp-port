#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <psyz.h>
#include <libspu.h>
#include <libsnd.h>
#include "libsnd_private.h"

#define LEN(x) ((s32)(sizeof(x) / sizeof(*(x))))
#define SEQ_SEP(a, s) ((a) | ((s) << 8))
#define SELF_SEP 0x21
#define MIDI_NOTE_OFF 0x80
#define MIDI_NOTE_ON 0x90
#define MIDI_CONTROL 0xB0
#define MIDI_PROGRAM 0xC0
#define MIDI_PRESSURE 0xD0
#define MIDI_BEND 0xE0
#define MIDI_META 0xFF
#define META_TEMPO 0x51
#define META_END 0x2F
#define MIDI_CC_DATA_ENTRY 6
#define MIDI_CC_MAIN_VOLUME 7
#define MIDI_CC_PAN 10
#define MIDI_CC_DAMPER 64
#define MIDI_CC_NRPN_LSB 98
#define MIDI_CC_NRPN_MSB 99
#define MIDI_CC_RPN_LSB 100
#define MIDI_CC_RPN_MSB 101
#define NRPN_LOOP_START 20
#define NRPN_LOOP_END 30
#define NRPN_MARK_CALLBACK 40
#define SEQ_FLAG_DECRESCENDO SEQ_FLAG_20
#define SEQ_FLAG_ACCEL 0x40
#define SEQ_FLAG_RITARD 0x80
#define TICK_UNITS 10
#define BEND_CENTER 0x2000
#define BEND_FINE_PER_SEMITONE 128
#define NOISE_VAG 0xFF

extern void Psyz_SpuBindExternalRegs(unsigned short* regs);
extern void Psx_SpuSetMusicVoiceMask(unsigned int mask);
extern void Psx_SpuMarkNextKeyOnMusic(int voice);

typedef struct {
    unsigned char msb;
    unsigned char lsb;
    unsigned char has_msb;
    unsigned char has_lsb;
    unsigned char loop_count;
    unsigned char has_loop_count;
} SeqNrpnState;

static SeqNrpnState s_nrpn[32][16];
static unsigned short s_damper_mask[32][16];
static unsigned char s_voice_damper_deferred[NUM_VOICES];

static const unsigned short s_pitch_table[196] = {
    0x1000, 0x100E, 0x101D, 0x102C, 0x103B, 0x104A, 0x1059, 0x1068, 0x1078,
    0x1087, 0x1096, 0x10A5, 0x10B5, 0x10C4, 0x10D4, 0x10E3, 0x10F3, 0x1103,
    0x1113, 0x1122, 0x1132, 0x1142, 0x1152, 0x1162, 0x1172, 0x1182, 0x1193,
    0x11A3, 0x11B3, 0x11C4, 0x11D4, 0x11E5, 0x11F5, 0x1206, 0x1216, 0x1227,
    0x1238, 0x1249, 0x125A, 0x126B, 0x127C, 0x128D, 0x129E, 0x12AF, 0x12C1,
    0x12D2, 0x12E3, 0x12F5, 0x1306, 0x1318, 0x132A, 0x133C, 0x134D, 0x135F,
    0x1371, 0x1383, 0x1395, 0x13A7, 0x13BA, 0x13CC, 0x13DE, 0x13F1, 0x1403,
    0x1416, 0x1428, 0x143B, 0x144E, 0x1460, 0x1473, 0x1486, 0x1499, 0x14AC,
    0x14BF, 0x14D3, 0x14E6, 0x14F9, 0x150D, 0x1520, 0x1534, 0x1547, 0x155B,
    0x156F, 0x1583, 0x1597, 0x15AB, 0x15BF, 0x15D3, 0x15E7, 0x15FB, 0x1610,
    0x1624, 0x1638, 0x164D, 0x1662, 0x1676, 0x168B, 0x16A0, 0x16B5, 0x16CA,
    0x16DF, 0x16F4, 0x170A, 0x171F, 0x1734, 0x174A, 0x175F, 0x1775, 0x178B,
    0x17A1, 0x17B6, 0x17CC, 0x17E2, 0x17F9, 0x180F, 0x1825, 0x183B, 0x1852,
    0x1868, 0x187F, 0x1896, 0x18AC, 0x18C3, 0x18DA, 0x18F1, 0x1908, 0x191F,
    0x1937, 0x194E, 0x1965, 0x197D, 0x1995, 0x19AC, 0x19C4, 0x19DC, 0x19F4,
    0x1A0C, 0x1A24, 0x1A3C, 0x1A55, 0x1A6D, 0x1A85, 0x1A9E, 0x1AB7, 0x1ACF,
    0x1AE8, 0x1B01, 0x1B1A, 0x1B33, 0x1B4C, 0x1B66, 0x1B7F, 0x1B98, 0x1BB2,
    0x1BCC, 0x1BE5, 0x1BFF, 0x1C19, 0x1C33, 0x1C4D, 0x1C67, 0x1C82, 0x1C9C,
    0x1CB7, 0x1CD1, 0x1CEC, 0x1D07, 0x1D22, 0x1D3D, 0x1D58, 0x1D73, 0x1D8E,
    0x1DA9, 0x1DC5, 0x1DE0, 0x1DFC, 0x1E18, 0x1E34, 0x1E50, 0x1E6C, 0x1E88,
    0x1EA4, 0x1EC1, 0x1EDD, 0x1EFA, 0x1F16, 0x1F33, 0x1F50, 0x1F6D, 0x1F8A,
    0x1FA7, 0x1FC5, 0x1FE2, 0x2000, 0x0000, 0x0000, 0x0000,
};

static unsigned short PitchFromSemitones(int semitones, int step) {
    int octave = semitones / 12;
    int semitone = semitones % 12;
    unsigned int pitch;
    int shift;

    if (semitone < 0) {
        semitone += 12;
        octave -= 1;
    }
    if (step < 0) {
        step = 0;
    } else if (step >= 16) {
        step = 15;
    }
    pitch = s_pitch_table[semitone * 16 + step];
    shift = octave - 5;
    if (shift > 0) {
        pitch = shift >= 16 ? 0x3FFF : (pitch << shift);
    } else if (shift < 0) {
        pitch = -shift >= 16 ? 0 : (pitch >> -shift);
    }
    return (unsigned short)pitch;
}

unsigned short note2pitch(void) {
    int semitones = (short)(_svm_cur.note + (60 - _svm_cur.tone_center));
    int step = _svm_cur.tone_shift / 8;
    return PitchFromSemitones(semitones, step);
}

unsigned short note2pitch2(unsigned short note, unsigned short fine) {
    int tone = _svm_cur.tone + (_svm_cur.fake_program * 16);
    int step = (fine + _svm_tn[tone].shift) / 8;
    int octave_base = 0;
    int semitones;

    if (step >= 16) {
        octave_base = 1;
        step -= 16;
    }
    semitones = (short)(octave_base + (note + 60 - _svm_tn[tone].center));
    return PitchFromSemitones(semitones, step);
}

extern short _snd_seq_s_max;
extern short _snd_seq_t_max;
extern int _snd_ev_flag;
extern SndSsMarkCallbackProc _SsMarkCallback[32][16];
extern unsigned int VBLANK_MINUS;
extern int _snd_openflag;
extern SPU_RXX* _svm_sreg;

static void SetVoiceData(int nVoice, unsigned short* data) {
    for (int i = 0; i < 8; i++) {
        Psyz_SpuWrite(nVoice * 0x10 + i * 2, data[i]);
    }
}

static void SetStateData(unsigned short* data, unsigned nWords) {
    for (unsigned i = 0; i < nWords; i++) {
        Psyz_SpuWrite(0x180 + i * 2, data[i]);
    }
}

static unsigned short default_voice[] = {0, 0, 0x1000, 0x3000, 0x00BF, 0, 0, 0};
static unsigned short default_state[] = {
    0x3FFF, 0x3FFF, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000};

void _SsInit(void) {
    int i, j;

    _svm_sreg = (SPU_RXX*)_spu_RXX;
    Psyz_SpuBindExternalRegs((unsigned short*)_spu_RXX);
    Psx_SpuSetMusicVoiceMask(0);
    for (i = 0; i < NUM_VOICES; i++) {
        SetVoiceData(i, default_voice);
        s_voice_damper_deferred[i] = 0;
    }
    SetStateData(default_state, LEN(default_state));

    _SsVmInit(NUM_VOICES);
    for (j = 0; j < LEN(_SsMarkCallback); j++) {
        for (i = 0; i < LEN(*_SsMarkCallback); i++) {
            _SsMarkCallback[j][i] = NULL;
            s_nrpn[j][i].msb = 0;
            s_nrpn[j][i].lsb = 0;
            s_nrpn[j][i].has_msb = 0;
            s_nrpn[j][i].has_lsb = 0;
            s_nrpn[j][i].loop_count = 0;
            s_nrpn[j][i].has_loop_count = 0;
            s_damper_mask[j][i] = 0;
        }
    }

    VBLANK_MINUS = 60;
    _snd_openflag = 0;
    _snd_ev_flag = 0;
}

static struct SeqStruct* Score(short access, short seq) {
    return &_ss_score[access][seq];
}

static int ReadByte(struct SeqStruct* score) { return *score->seq_ptr++; }

static void ApplyLevels(int i, int volume, int pan) {
    struct SpuVoice* v = &_svm_voice[i];
    unsigned left, right, scale, tone;
    unsigned char p;

    if (_SsVmVSetUp(v->vabId, v->prog)) {
        return;
    }
    tone = v->fake_program * 16 + v->tone;
    scale = _svm_vh->mvol * (unsigned)volume * 0x3FFF / 0x3F01;
    scale = scale * _svm_pg[v->prog].mvol * _svm_tn[tone].vol / 0x3F01;
    left = right = scale;
    if (v->seq_sep_no != SELF_SEP) {
        struct SeqStruct* score = Score(v->seq_sep_no & 0xFF, v->seq_sep_no >> 8);
        left = scale * score->voll / 127;
        right = scale * score->volr / 127;
    }
    p = _svm_tn[tone].pan;
    if (p < 64) {
        right = right * p / 63;
    } else {
        left = left * (127 - p) / 63;
    }
    p = _svm_pg[v->prog].mpan;
    if (p < 64) {
        right = right * p / 63;
    } else {
        left = left * (127 - p) / 63;
    }
    p = (unsigned char)pan;
    if (p < 64) {
        right = right * p / 63;
    } else {
        left = left * (127 - p) / 63;
    }
    if (_svm_stereo_mono == 1) {
        left = right = left > right ? left : right;
    }
    ((short*)_svm_sreg_buf)[i * 8 + 0] = (short)(left * left / 0x3FFF);
    ((short*)_svm_sreg_buf)[i * 8 + 1] = (short)(right * right / 0x3FFF);
    _svm_sreg_dirty[i] |= 3;
}

static int IsChannelVoice(int i, short sep, int channel) {
    return _svm_voice[i].seq_sep_no == sep && _svm_voice[i].pad4[0] == channel;
}

static void RefreshChannel(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    int channel = score->channel_idx;
    int i;

    for (i = 0; i < _SsVmMaxVoice; i++) {
        if (IsChannelVoice(i, SEQ_SEP(access, seq), channel)) {
            ApplyLevels(i, _svm_voice[i].voll1 * score->vol[channel] / 127,
                        score->panpot[channel]);
        }
    }
}

void _SsNoteOn(short access, short seq, unsigned char note, unsigned char vel) {
    struct SeqStruct* score = Score(access, seq);
    short sep = SEQ_SEP(access, seq);
    int channel = score->channel_idx;
    int prog = score->programs[channel];
    int tone, i, tn;

    if (vel == 0) {
        int damper_on = (access >= 0 && access < 32 && seq >= 0 && seq < 16) &&
                        ((s_damper_mask[access][seq] & (1u << channel)) != 0);
        for (i = 0; i < _SsVmMaxVoice; i++) {
            struct SpuVoice* v = &_svm_voice[i];
            if (v->note != note || v->prog != prog || v->seq_sep_no != sep ||
                v->vabId != score->vab_id || v->pad4[0] != channel) {
                continue;
            }
            if (damper_on) {
                s_voice_damper_deferred[i] = 1;
                continue;
            }
            s_voice_damper_deferred[i] = 0;
            if (v->vag_idx == NOISE_VAG) {
                vmNoiseOff(i);
            } else {
                _svm_cur.voice = i;
                _SsVmKeyOffNow(0);
            }
        }
        return;
    }
    if (_SsVmVSetUp(score->vab_id, prog)) {
        return;
    }
    for (tone = 0; tone < _svm_pg[prog].tones; tone++) {
        tn = _svm_cur.fake_program * 16 + tone;
        if (note < _svm_tn[tn].min || note > _svm_tn[tn].max || _svm_tn[tn].vag == 0) {
            continue;
        }
        _svm_cur.seq_sep_no = sep;
        _svm_cur.note = note;
        _svm_cur.fine = 0;
        _svm_cur.tone = tone;
        _svm_cur.pan = score->panpot[channel];
        _svm_cur.volume = vel * score->vol[channel] / 127;
        _svm_cur.mvol = _svm_pg[prog].mvol;
        _svm_cur.mpan = _svm_pg[prog].mpan;
        _svm_cur.prog_tones = _svm_pg[prog].tones;
        _svm_cur.tone_prior = _svm_tn[tn].prior;
        _svm_cur.tone_vag_idx = _svm_tn[tn].vag;
        _svm_cur.tone_vol = _svm_tn[tn].vol;
        _svm_cur.tone_pan = _svm_tn[tn].pan;
        _svm_cur.tone_center = _svm_tn[tn].center;
        _svm_cur.tone_shift = _svm_tn[tn].shift;
        _svm_cur.tone_mode = _svm_tn[tn].mode;
        _svm_cur.tone_min = _svm_tn[tn].min;
        _svm_cur.tone_max = _svm_tn[tn].max;
        i = _SsVmAlloc(0);
        if (i >= _SsVmMaxVoice) {
            continue;
        }
        _svm_cur.voice = i;
        _svm_voice[i].seq_sep_no = sep;
        _svm_voice[i].vabId = score->vab_id;
        _svm_voice[i].fake_program = _svm_cur.fake_program;
        _svm_voice[i].prog = prog;
        _svm_voice[i].vag_idx = _svm_cur.tone_vag_idx;
        _svm_voice[i].tone = tone;
        _svm_voice[i].note = note;
        _svm_voice[i].voll1 = vel;
        _svm_voice[i].pan = score->panpot[channel];
        _svm_voice[i].pad4[0] = (u8)channel;
        _svm_voice[i].unk1b = 1;
        s_voice_damper_deferred[i] = 0;
        _SsVmDoAllocate();
        Psx_SpuMarkNextKeyOnMusic(i);
        if (_svm_cur.tone_vag_idx == NOISE_VAG) {
            vmNoiseOn(i);
        } else {
            _SsVmKeyOnNow(1, note2pitch2(note, 0));
        }
    }
}

void _SsSetProgramChange(short access, short seq, unsigned char prog) {
    struct SeqStruct* score = Score(access, seq);
    score->programs[score->channel_idx] = prog;
}

void _SsSetPitchBend(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    int lsb = ReadByte(score);
    int bend = ((ReadByte(score) << 7) | lsb) - BEND_CENTER;
    int channel = score->channel_idx;
    int i, tn, range, total;

    for (i = 0; i < _SsVmMaxVoice; i++) {
        if (!IsChannelVoice(i, SEQ_SEP(access, seq), channel) ||
            _SsVmVSetUp(_svm_voice[i].vabId, _svm_voice[i].prog)) {
            continue;
        }
        _svm_cur.tone = _svm_voice[i].tone;
        tn = _svm_cur.fake_program * 16 + _svm_cur.tone;
        range = bend >= 0 ? _svm_tn[tn].pbmax : _svm_tn[tn].pbmin;
        total = _svm_voice[i].note * BEND_FINE_PER_SEMITONE +
                bend * range * BEND_FINE_PER_SEMITONE / BEND_CENTER;
        if (total < 0) {
            total = 0;
        }
        ((short*)_svm_sreg_buf)[i * 8 + 2] =
            (short)note2pitch2((unsigned short)(total / BEND_FINE_PER_SEMITONE),
                               (unsigned short)(total % BEND_FINE_PER_SEMITONE));
        _svm_sreg_dirty[i] |= 4;
    }
}

static int Rewind(struct SeqStruct* score) {
    if (score->l_count != 0 && ++score->unk21 >= score->l_count) {
        return 0;
    }
    score->seq_ptr = score->loop_pos;
    return 1;
}

static void Stop(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    score->play_mode = SSPLAY_PAUSE;
    score->flags &= ~SEQ_FLAG_1;
    score->unkAC = 0;
    _SsVmSeqKeyOff(SEQ_SEP(access, seq));
}

static int ControlSlot(int cc) {
    switch (cc) {
    case MIDI_CC_DATA_ENTRY:
        return CC_DATAENTRY;
    case MIDI_CC_MAIN_VOLUME:
        return CC_MAINVOL;
    case MIDI_CC_PAN:
        return CC_PANPOT;
    case MIDI_CC_DAMPER:
        return CC_DAMPER;
    case MIDI_CC_NRPN_LSB:
        return CC_NRPN2;
    case MIDI_CC_NRPN_MSB:
        return CC_NRPN1;
    case MIDI_CC_RPN_LSB:
        return CC_RPN2;
    case MIDI_CC_RPN_MSB:
        return CC_RPN1;
    }
    return -1;
}

void _SsSetControlChange(short access, short seq, unsigned char cc) {
    int slot = ControlSlot(cc);
    int value = ReadByte(Score(access, seq));

    if (slot >= 0 && SsFCALL.control[slot]) {
        SsFCALL.control[slot](access, seq, value);
    }
}

void _SsContMainVol(short access, short seq, unsigned char value) {
    struct SeqStruct* score = Score(access, seq);
    score->vol[score->channel_idx] = value;
    RefreshChannel(access, seq);
}

void _SsContPanpot(short access, short seq, unsigned char value) {
    struct SeqStruct* score = Score(access, seq);
    int channel = score->channel_idx;
    int i;

    score->panpot[channel] = value;
    for (i = 0; i < _SsVmMaxVoice; i++) {
        if (IsChannelVoice(i, SEQ_SEP(access, seq), channel)) {
            _svm_voice[i].pan = (char)value;
        }
    }
    RefreshChannel(access, seq);
}

void _SsContNrpn1(short access, short seq, unsigned char value) {
    struct SeqStruct* score = Score(access, seq);

    if (access >= 0 && access < 32 && seq >= 0 && seq < 16) {
        s_nrpn[access][seq].msb = value;
        s_nrpn[access][seq].has_msb = 1;
        s_nrpn[access][seq].has_lsb = 0;
    }
    if (value == NRPN_LOOP_START) {
        score->loop_pos = score->seq_ptr;
        score->unk21 = 0;
        if (access >= 0 && access < 32 && seq >= 0 && seq < 16) {
            s_nrpn[access][seq].has_loop_count = 0;
        }
    } else if (value == NRPN_LOOP_END) {
        if (access >= 0 && access < 32 && seq >= 0 && seq < 16 &&
            s_nrpn[access][seq].has_loop_count) {
            unsigned char count = s_nrpn[access][seq].loop_count;
            if (count == 0) {
                return;
            }
            if (count < 127) {
                count--;
                s_nrpn[access][seq].loop_count = count;
                if (count == 0) {
                    return;
                }
            }
            score->seq_ptr = score->loop_pos;
        } else {
            Rewind(score);
        }
    }
}

void _SsContNrpn2(short access, short seq, unsigned char value) {
    if (access >= 0 && access < 32 && seq >= 0 && seq < 16) {
        s_nrpn[access][seq].lsb = value;
        s_nrpn[access][seq].has_lsb = 1;
        s_nrpn[access][seq].has_msb = 0;
    }
}

void _SsContDamper(short access, short seq, unsigned char value) {
    struct SeqStruct* score = Score(access, seq);
    int channel = score->channel_idx;
    short sep = SEQ_SEP(access, seq);
    int i;

    if (access < 0 || access >= 32 || seq < 0 || seq >= 16) {
        return;
    }
    if (value >= 64) {
        s_damper_mask[access][seq] |= (unsigned short)(1u << channel);
        _svm_damper = 2;
        return;
    }
    s_damper_mask[access][seq] &= (unsigned short)~(1u << channel);
    _svm_damper = 0;
    for (i = 0; i < _SsVmMaxVoice; i++) {
        if (!s_voice_damper_deferred[i]) {
            continue;
        }
        if (_svm_voice[i].seq_sep_no != sep || _svm_voice[i].pad4[0] != channel) {
            continue;
        }
        s_voice_damper_deferred[i] = 0;
        if (_svm_voice[i].vag_idx == NOISE_VAG) {
            vmNoiseOff(i);
        } else {
            _svm_cur.voice = i;
            _SsVmKeyOffNow(0);
        }
    }
}

void _SsContDataEntry(short access, short seq, unsigned char value) {
    struct SeqStruct* score = Score(access, seq);
    SeqNrpnState* st;

    if (access < 0 || access >= 32 || seq < 0 || seq >= 16) {
        return;
    }
    st = &s_nrpn[access][seq];
    if (st->has_msb) {
        if (st->msb == NRPN_LOOP_START) {
            st->loop_count = value;
            st->has_loop_count = 1;
            score->unk21 = 0;
        } else if (st->msb == NRPN_MARK_CALLBACK) {
            if (_SsMarkCallback[access][seq] != NULL) {
                _SsMarkCallback[access][seq](access, seq, (short)value);
            }
        }
        st->has_msb = 0;
        return;
    }
    if (st->has_lsb) {
        if (st->lsb < NUM_DE && SsFCALL.ccentry[st->lsb] != NULL) {
            int prog = score->programs[score->channel_idx];
            if (_SsVmVSetUp(score->vab_id, prog) == 0) {
                VagAtr attr = _svm_tn[_svm_cur.fake_program * 16];
                typedef void (*CcEntryFn)(short, short, short, VagAtr, short, unsigned char);
                ((CcEntryFn)SsFCALL.ccentry[st->lsb])(
                    score->vab_id, (short)prog, 0, attr, 0, value);
            }
        }
        st->has_lsb = 0;
    }
}

void _SsContRpn1(short access, short seq, unsigned char value) {
    (void)access;
    (void)seq;
    (void)value;
}
void _SsContRpn2(short access, short seq, unsigned char value) {
    (void)access;
    (void)seq;
    (void)value;
}

static void SetTempoRate(struct SeqStruct* score) {
    unsigned ticks = (unsigned)(score->resolution * score->tempo);
    unsigned frame = 60 * VBLANK_MINUS;

    if (ticks == 0) {
        score->unk52 = score->unk54 = 1;
        return;
    }
    if (ticks * 10 < frame) {
        score->unk52 = score->unk54 = (s16)(10 * frame / ticks);
    } else {
        score->unk52 = -1;
        score->unk54 = (s16)(ticks * 10 / frame);
        if (frame / 2 < ticks * 10 % frame) {
            score->unk54++;
        }
    }
}

void _SsGetMetaEvent(short access, short seq, unsigned char type) {
    struct SeqStruct* score = Score(access, seq);
    int length = ReadByte(score);
    int usec;

    if (type == META_END) {
        if (!Rewind(score)) {
            Stop(access, seq);
        }
    } else if (type == META_TEMPO && length == 3) {
        usec = score->seq_ptr[0] << 16 | score->seq_ptr[1] << 8 | score->seq_ptr[2];
        if (usec) {
            score->tempo = 60000000 / usec;
            SetTempoRate(score);
        }
        score->seq_ptr += length;
    } else {
        score->seq_ptr += length;
    }
}

static void RunEvent(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    int status = *score->seq_ptr;
    int note, vel;

    if (status & 0x80) {
        score->seq_ptr++;
        if (status != MIDI_META) {
            score->running_status = (u8)status;
        }
    } else {
        status = score->running_status;
    }
    if (status == MIDI_META) {
        SsFCALL.metaevent(access, seq, (unsigned char)ReadByte(score));
        return;
    }
    score->channel_idx = status & 0xF;
    switch (status & 0xF0) {
    case MIDI_NOTE_OFF:
        note = ReadByte(score);
        ReadByte(score);
        SsFCALL.noteon(access, seq, (unsigned char)note, 0);
        break;
    case MIDI_NOTE_ON:
        note = ReadByte(score);
        vel = ReadByte(score);
        SsFCALL.noteon(access, seq, (unsigned char)note, (unsigned char)vel);
        break;
    case MIDI_CONTROL:
        SsFCALL.control[CC_NUMBER](access, seq, (unsigned char)ReadByte(score));
        break;
    case MIDI_PROGRAM:
        SsFCALL.programchange(access, seq, (unsigned char)ReadByte(score));
        break;
    case MIDI_PRESSURE:
        ReadByte(score);
        break;
    case MIDI_BEND:
        SsFCALL.pitchbend(access, seq);
        break;
    default:
        score->seq_ptr += 2;
        break;
    }
}

void _SsSeqPlay(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    int span;

    if (score->play_mode != SSPLAY_PLAY) {
        return;
    }
    if (score->unkAC == 0) {
        score->unkAC = 1;
        score->tempo = (s32)score->unk94;
        score->delta_value = score->unk84;
    }
    if (score->delta_value > score->unk54) {
        if (score->unk52 > 0) {
            score->unk52--;
        } else if (score->unk52 == 0) {
            score->unk52 = score->unk54;
            score->delta_value--;
        } else {
            score->delta_value -= score->unk54;
        }
        return;
    }
    span = score->delta_value;
    do {
        do {
            RunEvent(access, seq);
            if (score->play_mode != SSPLAY_PLAY) {
                return;
            }
            score->delta_value = _SsReadDeltaValue(access, seq);
        } while (score->delta_value == 0);
        span += score->delta_value;
    } while (span < score->unk54);
    score->delta_value = span - score->unk54;
}

void _SsSndTempo(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    if (score->unkA4 > 0 && score->unkA8 > 0) {
        int remaining = (int)score->unkA4;
        int diff = score->unkA8 - score->tempo;
        int step = diff / remaining;
        if (step == 0 && diff != 0) {
            step = diff > 0 ? 1 : -1;
        }
        score->tempo += step;
        if (score->tempo < 1) {
            score->tempo = 1;
        }
        SetTempoRate(score);
        score->unkA4--;
        if (score->unkA4 == 0 || score->tempo == score->unkA8) {
            score->tempo = score->unkA8;
            SetTempoRate(score);
            score->unkA4 = 0;
            score->flags &= ~(SEQ_FLAG_ACCEL | SEQ_FLAG_RITARD);
        }
        return;
    }
    score->flags &= ~(SEQ_FLAG_ACCEL | SEQ_FLAG_RITARD);
}

void SsSetMarkCallback(short access, short seq, SsMarkCallbackProc proc) {
    _SsMarkCallback[access][seq] = (SndSsMarkCallbackProc)proc;
}

void _SsVmGetSeqVol(short sep, short* voll, short* volr) {
    struct SeqStruct* score = Score(sep & 0xFF, (sep >> 8) & 0xFF);
    *voll = (short)score->voll;
    *volr = (short)score->volr;
}

short _SsVmSetSeqVol(short seq_sep_no, u16 voll, u16 volr, short arg3) {
    struct SeqStruct* score = Score(seq_sep_no & 0xFF, (seq_sep_no >> 8) & 0xFF);
    int i;

    _svm_cur.seq_sep_no = seq_sep_no;
    if (voll == 0) {
        voll = 1;
    }
    if (volr == 0) {
        volr = 1;
    }
    score->voll = voll > 127 ? 127 : voll;
    score->volr = volr > 127 ? 127 : volr;
    if (arg3 == 1) {
        for (i = 0; i < _SsVmMaxVoice; i++) {
            if ((u16)_svm_voice[i].seq_sep_no == (u16)seq_sep_no) {
                int channel = _svm_voice[i].pad4[0];
                if (channel < 0 || channel >= 16) {
                    channel = score->channel_idx;
                }
                ApplyLevels(i, _svm_voice[i].voll1 * score->vol[channel] / 127,
                            score->panpot[channel]);
            }
        }
    }
    return _svm_cur.seq_sep_no;
}

void _SsVmSeqKeyOff(s16 seq_sep_num) {
    int i;

    for (i = 0; i < _SsVmMaxVoice; i++) {
        if (_svm_voice[i].seq_sep_no == seq_sep_num) {
            _svm_cur.voice = (u8)i;
            _SsVmKeyOffNow(0);
        }
    }
}

static void SetSeqVol(short access, short seq, int left, int right) {
    _SsVmSetSeqVol(SEQ_SEP(access, seq), (u16)left, (u16)right, 1);
}

void _SsSndDecrescendo(short access, short seq) {
    struct SeqStruct* score = Score(access, seq);
    u16 voll, volr;
    int rate = score->unk4C;

    score->v_time_r--;
    if (rate > 0) {
        if (score->v_time_r % rate == 0) {
            score->vol_r--;
            if (score->vol_r <= 0) {
                score->flags &= ~SEQ_FLAG_DECRESCENDO;
            } else {
                _SsVmGetSeqVol(SEQ_SEP(access, seq), (short*)&voll, (short*)&volr);
                if (voll - score->vol_r <= 0 || volr - score->vol_r <= 0 || voll == 1) {
                    SetSeqVol(access, seq, 1, 1);
                } else {
                    SetSeqVol(access, seq, voll - 1, volr - 1);
                }
            }
        }
    } else {
        score->vol_r += rate;
        if (score->vol_r <= 0) {
            score->flags &= ~SEQ_FLAG_DECRESCENDO;
        } else {
            _SsVmGetSeqVol(SEQ_SEP(access, seq), (short*)&voll, (short*)&volr);
            if ((unsigned)score->vol_l < (unsigned)((score->v_time_l - score->v_time_r) * -rate)) {
                SetSeqVol(access, seq, 1, 1);
            } else if (-rate < voll) {
                SetSeqVol(access, seq, voll + rate, volr + rate);
            } else {
                score->flags &= ~SEQ_FLAG_DECRESCENDO;
            }
        }
    }
    if (score->v_time_r == 0 || score->vol_r == 0) {
        score->flags &= ~SEQ_FLAG_DECRESCENDO;
    }
    _SsVmGetSeqVol(SEQ_SEP(access, seq), (short*)&score->unk5C, (short*)&score->unk5E);
}

static void SetDecrescendo(short access, short seq, short vol, long v_time) {
    _SsSndSetVolData(access, seq, vol, (int)v_time);
    Score(access, seq)->flags |= SEQ_FLAG_DECRESCENDO;
    Score(access, seq)->flags &= ~SEQ_FLAG_10;
}

void SsSeqSetDecrescendo(short access, short vol, long v_time) {
    SetDecrescendo(access, 0, vol, v_time);
}

void SsSepSetDecrescendo(short access, short seq, short vol, long v_time) {
    SetDecrescendo(access, seq, vol, v_time);
}

void vmNoiseOn(char voice) {
    _svm_voice[(int)voice].unk1b = 2;
    SpuSetNoiseVoice(1, 1u << voice);
    _SsVmKeyOnNow(1, note2pitch2(_svm_cur.note, _svm_cur.fine));
}

static void StartRamp(short voice, short start, short end, short time, short* current, short* target,
                      short* step, short* period, short* count, short* active) {
    int ticks = time > 0 ? time : 1;
    int delta = (end - start) / ticks;
    *current = start;
    *target = end;
    *step = (short)(delta ? delta : (end > start ? 1 : -1));
    *period = 0;
    *count = 0;
    *active = 1;
    (void)voice;
}

static void StartVoiceRamp(short voice, short start, short end, short time, int is_vol) {
    struct SpuVoice* v = &_svm_voice[voice];
    if (is_vol) {
        StartRamp(voice, start, end, time, &v->start_vol, &v->end_vol, &v->unk1e, &v->unk20,
                  &v->unk22, &v->auto_vol);
    } else {
        StartRamp(voice, start, end, time, &v->start_pan, &v->end_pan, &v->unk2a, &v->unk2c,
                  &v->unk2e, &v->auto_pan);
    }
}

void SeAutoPan(short voice, short start, short end, short time) {
    StartVoiceRamp(voice, start, end, time, 0);
}

void SeAutoVol(short voice, short start, short end, short time) {
    StartVoiceRamp(voice, start, end, time, 1);
}

void SetAutoVol(short voice) {
    struct SpuVoice* v = &_svm_voice[voice];

    if (v->unk22-- > 0) {
        return;
    }
    v->start_vol += v->unk1e;
    if ((v->unk1e > 0 && v->start_vol >= v->end_vol) ||
        (v->unk1e < 0 && v->start_vol <= v->end_vol)) {
        v->start_vol = v->end_vol;
        v->auto_vol = 0;
    }
    v->unk22 = v->unk20;
    ApplyLevels(voice, v->start_vol, v->pan);
}

void _SsSndStop(short sep_access_num, short seq_num) {
    struct SeqStruct* score = Score(sep_access_num, seq_num);
    int i;

    score->flags &= ~(SEQ_FLAG_1 | SEQ_FLAG_2 | SEQ_FLAG_8 | SEQ_FLAG_400);
    score->flags |= SEQ_FLAG_4;
    if (sep_access_num >= 0 && sep_access_num < 32 && seq_num >= 0 && seq_num < 16) {
        s_damper_mask[sep_access_num][seq_num] = 0;
        s_nrpn[sep_access_num][seq_num].has_msb = 0;
        s_nrpn[sep_access_num][seq_num].has_lsb = 0;
    }
    for (i = 0; i < NUM_VOICES; i++) {
        if (_svm_voice[i].seq_sep_no == (sep_access_num | (seq_num << 8))) {
            s_voice_damper_deferred[i] = 0;
        }
    }
    _SsVmSeqKeyOff(sep_access_num | (seq_num << 8));
    score->play_mode = SSPLAY_PAUSE;
    score->unk88 = 0;
    score->unk1C = 0;
    score->unk18 = 0;
    score->unk19 = 0;
    score->unk1E = 0;
    score->fn_idx = 0;
    score->unk1B = 0;
    score->unk1F = 0;
    score->channel_idx = 0;
    score->unk21 = 0;
    score->unk1D = 0;
    score->unk15 = 0;
    score->running_status = 0;
    score->delta_value = score->unk84;
    score->unk94 = score->tempo;
    score->unk54 = score->unk56;
    score->seq_ptr = score->read_pos;
    score->next_sep_pos = score->read_pos;
    for (i = 0; i < 16; i++) {
        score->programs[i] = i;
        score->panpot[i] = 64;
        score->vol[i] = 127;
    }
    score->unk5C = 127;
    score->unk5E = 127;
}

void SsSeqStop(short seq_access_num) { _SsSndStop(seq_access_num, 0); }

void SsSepStop(short sep_access_num, short seq_num) { _SsSndStop(sep_access_num, seq_num); }

extern void* bof3_host_ptr(uint32_t address);
extern uint32_t bof3_guest_addr(const void* host);

typedef struct {
    int32_t snd_openflag;
    int32_t snd_ev_flag;
    int16_t snd_seq_s_max;
    int16_t snd_seq_t_max;
    uint32_t vblank_minus;
    uint32_t score_ptrs[32];
    uint8_t vab_used[NUM_VAB];
    uint32_t vab_vh[NUM_VAB];
    uint32_t vab_pg[NUM_VAB];
    uint32_t vab_tn[NUM_VAB];
    uint32_t vab_start[NUM_VAB];
    int32_t vab_total[NUM_VAB];
    uint32_t cur_vh;
    uint32_t cur_pg;
    uint32_t cur_tn;
    uint32_t cur_vg;
    uint16_t vab_count;
    int16_t stereo_mono;
    int16_t damper;
    uint16_t okon1;
    uint16_t okon2;
    uint16_t okof1;
    uint16_t okof2;
    uint16_t orev1;
    uint16_t orev2;
    char vm_max_voice;
    int32_t tick_mode;
    int32_t manual_tick;
    uint32_t tick_cb;
    uint32_t vsync_cb;
    uint8_t vsync_tick;
    uint8_t tick_unk11;
    uint8_t alarm_tick;
    int32_t tick_unk14;
    struct struct_svm cur;
    struct SpuVoice voices[NUM_VOICES];
    int envx_hist[16];
    SpuReverbAttr rattr;
    SPU_VOICE_REG sreg_buf[NUM_VOICES];
    char sreg_dirty[NUM_VOICES];
    SeqNrpnState nrpn[32][16];
    unsigned short damper_mask[32][16];
    unsigned char voice_damper_deferred[NUM_VOICES];
    uint32_t mark_cb[32][16];
    uint32_t fcall_noteon;
    uint32_t fcall_programchange;
    uint32_t fcall_pitchbend;
    uint32_t fcall_metaevent;
    uint32_t fcall_control[13];
    uint32_t fcall_ccentry[20];
} PsxSndSnapshotPod;

size_t Psx_SndSnapshotSize(void) { return sizeof(PsxSndSnapshotPod); }

int Psx_SndCaptureSnapshot(void* dst, size_t size) {
    PsxSndSnapshotPod pod;
    int i, j;

    if (dst == NULL || size != sizeof(pod)) {
        return 0;
    }
    memset(&pod, 0, sizeof(pod));
    pod.snd_openflag = _snd_openflag;
    pod.snd_ev_flag = _snd_ev_flag;
    pod.snd_seq_s_max = _snd_seq_s_max;
    pod.snd_seq_t_max = _snd_seq_t_max;
    pod.vblank_minus = VBLANK_MINUS;
    for (i = 0; i < 32; i++) {
        pod.score_ptrs[i] = bof3_guest_addr(_ss_score[i]);
    }
    for (i = 0; i < NUM_VAB; i++) {
        pod.vab_used[i] = _svm_vab_used[i];
        pod.vab_vh[i] = bof3_guest_addr(_svm_vab_vh[i]);
        pod.vab_pg[i] = bof3_guest_addr(_svm_vab_pg[i]);
        pod.vab_tn[i] = bof3_guest_addr(_svm_vab_tn[i]);
        pod.vab_start[i] = _svm_vab_start[i];
        pod.vab_total[i] = _svm_vab_total[i];
    }
    pod.cur_vh = bof3_guest_addr(_svm_vh);
    pod.cur_pg = bof3_guest_addr(_svm_pg);
    pod.cur_tn = bof3_guest_addr(_svm_tn);
    pod.cur_vg = bof3_guest_addr(_svm_vg);
    pod.vab_count = _svm_vab_count;
    pod.stereo_mono = _svm_stereo_mono;
    pod.damper = _svm_damper;
    pod.okon1 = _svm_okon1;
    pod.okon2 = _svm_okon2;
    pod.okof1 = _svm_okof1;
    pod.okof2 = _svm_okof2;
    pod.orev1 = _svm_orev1;
    pod.orev2 = _svm_orev2;
    pod.vm_max_voice = _SsVmMaxVoice;
    pod.tick_mode = _snd_seq_tick_env.tick_mode;
    pod.manual_tick = _snd_seq_tick_env.manual_tick;
    pod.tick_cb = bof3_guest_addr((const void*)(uintptr_t)_snd_seq_tick_env.tick_cb);
    pod.vsync_cb = bof3_guest_addr((const void*)(uintptr_t)_snd_seq_tick_env.vsync_cb);
    pod.vsync_tick = _snd_seq_tick_env.vsync_tick;
    pod.tick_unk11 = _snd_seq_tick_env.unk11;
    pod.alarm_tick = _snd_seq_tick_env.alarm_tick;
    pod.tick_unk14 = _snd_seq_tick_env.unk14;
    pod.cur = _svm_cur;
    memcpy(pod.voices, _svm_voice, sizeof(pod.voices));
    memcpy(pod.envx_hist, _svm_envx_hist, sizeof(pod.envx_hist));
    pod.rattr = _svm_rattr;
    memcpy(pod.sreg_buf, _svm_sreg_buf, sizeof(pod.sreg_buf));
    memcpy(pod.sreg_dirty, _svm_sreg_dirty, sizeof(pod.sreg_dirty));
    memcpy(pod.nrpn, s_nrpn, sizeof(pod.nrpn));
    memcpy(pod.damper_mask, s_damper_mask, sizeof(pod.damper_mask));
    memcpy(pod.voice_damper_deferred, s_voice_damper_deferred,
           sizeof(pod.voice_damper_deferred));
    for (j = 0; j < 32; j++) {
        for (i = 0; i < 16; i++) {
            pod.mark_cb[j][i] =
                bof3_guest_addr((const void*)(uintptr_t)_SsMarkCallback[j][i]);
        }
    }
    pod.fcall_noteon = bof3_guest_addr((const void*)(uintptr_t)SsFCALL.noteon);
    pod.fcall_programchange = bof3_guest_addr((const void*)(uintptr_t)SsFCALL.programchange);
    pod.fcall_pitchbend = bof3_guest_addr((const void*)(uintptr_t)SsFCALL.pitchbend);
    pod.fcall_metaevent = bof3_guest_addr((const void*)(uintptr_t)SsFCALL.metaevent);
    for (i = 0; i < 13; i++) {
        pod.fcall_control[i] = bof3_guest_addr((const void*)(uintptr_t)SsFCALL.control[i]);
    }
    for (i = 0; i < 20; i++) {
        pod.fcall_ccentry[i] = bof3_guest_addr((const void*)(uintptr_t)SsFCALL.ccentry[i]);
    }
    memcpy(dst, &pod, sizeof(pod));
    return 1;
}

int Psx_SndRestoreSnapshot(const void* src, size_t size) {
    PsxSndSnapshotPod pod;
    int i, j;

    if (src == NULL || size != sizeof(pod)) {
        return 0;
    }
    memcpy(&pod, src, sizeof(pod));
    _svm_sreg = (SPU_RXX*)_spu_RXX;
    Psyz_SpuBindExternalRegs((unsigned short*)_spu_RXX);
    _snd_openflag = pod.snd_openflag;
    _snd_ev_flag = pod.snd_ev_flag;
    _snd_seq_s_max = pod.snd_seq_s_max;
    _snd_seq_t_max = pod.snd_seq_t_max;
    VBLANK_MINUS = pod.vblank_minus;
    for (i = 0; i < 32; i++) {
        _ss_score[i] = (struct SeqStruct*)bof3_host_ptr(pod.score_ptrs[i]);
    }
    for (i = 0; i < NUM_VAB; i++) {
        _svm_vab_used[i] = pod.vab_used[i];
        _svm_vab_vh[i] = (VabHdr*)bof3_host_ptr(pod.vab_vh[i]);
        _svm_vab_pg[i] = (ProgAtr*)bof3_host_ptr(pod.vab_pg[i]);
        _svm_vab_tn[i] = (VagAtr*)bof3_host_ptr(pod.vab_tn[i]);
        _svm_vab_start[i] = pod.vab_start[i];
        _svm_vab_total[i] = pod.vab_total[i];
    }
    _svm_vh = (VabHdr*)bof3_host_ptr(pod.cur_vh);
    _svm_pg = (ProgAtr*)bof3_host_ptr(pod.cur_pg);
    _svm_tn = (VagAtr*)bof3_host_ptr(pod.cur_tn);
    _svm_vg = (u_long*)bof3_host_ptr(pod.cur_vg);
    _svm_vab_count = pod.vab_count;
    _svm_stereo_mono = pod.stereo_mono;
    _svm_damper = pod.damper;
    _svm_okon1 = pod.okon1;
    _svm_okon2 = pod.okon2;
    _svm_okof1 = pod.okof1;
    _svm_okof2 = pod.okof2;
    _svm_orev1 = pod.orev1;
    _svm_orev2 = pod.orev2;
    _SsVmMaxVoice = pod.vm_max_voice;
    _snd_seq_tick_env.tick_mode = pod.tick_mode;
    _snd_seq_tick_env.manual_tick = pod.manual_tick;
    _snd_seq_tick_env.tick_cb = (void (*)(void))(uintptr_t)bof3_host_ptr(pod.tick_cb);
    _snd_seq_tick_env.vsync_cb = (void (*)())(uintptr_t)bof3_host_ptr(pod.vsync_cb);
    _snd_seq_tick_env.vsync_tick = pod.vsync_tick;
    _snd_seq_tick_env.unk11 = pod.tick_unk11;
    _snd_seq_tick_env.alarm_tick = pod.alarm_tick;
    _snd_seq_tick_env.unk14 = pod.tick_unk14;
    _svm_cur = pod.cur;
    memcpy(_svm_voice, pod.voices, sizeof(_svm_voice));
    memcpy(_svm_envx_hist, pod.envx_hist, sizeof(_svm_envx_hist));
    _svm_rattr = pod.rattr;
    memcpy(_svm_sreg_buf, pod.sreg_buf, sizeof(_svm_sreg_buf));
    memcpy(_svm_sreg_dirty, pod.sreg_dirty, sizeof(_svm_sreg_dirty));
    memcpy(s_nrpn, pod.nrpn, sizeof(s_nrpn));
    memcpy(s_damper_mask, pod.damper_mask, sizeof(s_damper_mask));
    memcpy(s_voice_damper_deferred, pod.voice_damper_deferred,
           sizeof(s_voice_damper_deferred));
    for (j = 0; j < 32; j++) {
        for (i = 0; i < 16; i++) {
            _SsMarkCallback[j][i] =
                (SndSsMarkCallbackProc)(uintptr_t)bof3_host_ptr(pod.mark_cb[j][i]);
        }
    }
    SsFCALL.noteon = (sCb)(uintptr_t)bof3_host_ptr(pod.fcall_noteon);
    SsFCALL.programchange = (sCb)(uintptr_t)bof3_host_ptr(pod.fcall_programchange);
    SsFCALL.pitchbend = (sCb)(uintptr_t)bof3_host_ptr(pod.fcall_pitchbend);
    SsFCALL.metaevent = (sCb)(uintptr_t)bof3_host_ptr(pod.fcall_metaevent);
    for (i = 0; i < 13; i++) {
        SsFCALL.control[i] = (sCb)(uintptr_t)bof3_host_ptr(pod.fcall_control[i]);
    }
    for (i = 0; i < 20; i++) {
        SsFCALL.ccentry[i] = (sCb)(uintptr_t)bof3_host_ptr(pod.fcall_ccentry[i]);
    }
    return 1;
}
