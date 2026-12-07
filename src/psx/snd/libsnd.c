#include <stdint.h>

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
#define SEQ_FLAG_DECRESCENDO SEQ_FLAG_20
#define TICK_UNITS 10
#define BEND_CENTER 0x2000
#define BEND_FINE_PER_SEMITONE 128
#define NOISE_VAG 0xFF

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
    for (i = 0; i < NUM_VOICES; i++) {
        SetVoiceData(i, default_voice);
    }
    SetStateData(default_state, LEN(default_state));

    _SsVmInit(NUM_VOICES);
    for (j = 0; j < LEN(_SsMarkCallback); j++) {
        for (i = 0; i < LEN(*_SsMarkCallback); i++) {
            _SsMarkCallback[j][i] = NULL;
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
    return _svm_voice[i].seq_sep_no == sep && _svm_voice[i].pad4[0] == channel &&
           _svm_voice[i].unk1b == 1;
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
        for (i = 0; i < _SsVmMaxVoice; i++) {
            struct SpuVoice* v = &_svm_voice[i];
            if (v->note != note || v->prog != prog || v->seq_sep_no != sep ||
                v->vabId != score->vab_id) {
                continue;
            }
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
        _SsVmDoAllocate();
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

    if (value == NRPN_LOOP_START) {
        score->loop_pos = score->seq_ptr;
    } else if (value == NRPN_LOOP_END) {
        Rewind(score);
    }
}

void _SsContDamper(short access, short seq, unsigned char value) {}
void _SsContDataEntry(short access, short seq, unsigned char value) {}
void _SsContNrpn2(short access, short seq, unsigned char value) {}
void _SsContRpn1(short access, short seq, unsigned char value) {}
void _SsContRpn2(short access, short seq, unsigned char value) {}

static void SetTempoRate(struct SeqStruct* score) {
    unsigned ticks = (unsigned)(score->resolution * score->tempo);
    unsigned frame = 60 * VBLANK_MINUS;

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
    Score(access, seq)->flags &= ~(0x40 | 0x80);
}

void SsSetMarkCallback(short access, short seq, SsMarkCallbackProc proc) {
    _SsMarkCallback[access][seq] = (SndSsMarkCallbackProc)proc;
}

void _SsVmGetSeqVol(short sep, short* voll, short* volr) {
    struct SeqStruct* score = Score(sep & 0xFF, (sep >> 8) & 0xFF);
    *voll = (short)score->voll;
    *volr = (short)score->volr;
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
