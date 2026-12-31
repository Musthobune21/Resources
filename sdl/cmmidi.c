#include "compiler.h"

#include "np2.h"
#include "commng.h"
#include <common/mimpidef.h>
#include <sound/sound.h>
#include <cpucore.h>
#include <pccore.h>

#include <sys/types.h>
#include <sys/stat.h>
#if defined(__LIBRETRO__) && defined(_MSC_VER)
#include <time.h>
#else
#include <sys/time.h>
#endif
#include <fcntl.h>
#if !defined(_MSC_VER)
#include <unistd.h>
#endif
#if defined(__LIBRETRO__)
#include <retro_dirent.h>
#else
#if defined(_WIN32)
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#endif
#endif

#if defined(_MSC_VER) || defined(_MSC_EXTENSIONS)
#include <time.h>
#define DELTA_EPOCH_IN_MICROSECS  11644473600000000Ui64

#if WINAPI_FAMILY == WINAPI_FAMILY_APP
struct timeval {
	long tv_sec;
	long tv_usec;
};
#endif

struct timezone
{
	int tz_minuteswest;	/* minutes W of Greenwich */
	int tz_dsttime;			/* type of dst correction */
};

static int gettimeofday(struct timeval *tv, struct timezone *tz)
{
	FILETIME ft;
	unsigned __int64 tmpres = 0;
	static int tzflag;

	if (NULL != tv)
	{
		GetSystemTimeAsFileTime(&ft);

		tmpres |= ft.dwHighDateTime;
		tmpres <<= 32;
		tmpres |= ft.dwLowDateTime;

		/*converting file time to unix epoch*/
		tmpres -= DELTA_EPOCH_IN_MICROSECS; 
		tmpres /= 10;  /*convert into microseconds*/
		tv->tv_sec = (long)(tmpres / 1000000UL);
		tv->tv_usec = (long)(tmpres % 1000000UL);
	}

	if (NULL != tz)
	{
		if (!tzflag)
		{
			_tzset();
			tzflag++;
		}
		tz->tz_minuteswest = _timezone / 60;
		tz->tz_dsttime = _daylight;
	}

	return 0;
}
#endif

#include "sound/vermouth/vermouth.h"

// Tiny Soundfont
#ifdef USE_TSF_MIDI
#define TSF_IMPLEMENTATION
#include "tsf.h"
#include <limits.h>
static tsf* g_tsf = NULL;
#endif

struct _cmmidi;
typedef struct _cmmidi	_CMMIDI;
typedef struct _cmmidi	*CMMIDI;

#ifdef USE_TSF_MIDI
static void
midiout_tsf(CMMIDI midi, UINT32 msg, UINT cnt)
{
    UINT8 status, d1, d2, ch, type;
    (void)midi;(void)cnt;
    if (g_tsf == NULL) return;

    status = (UINT8)(msg & 0xFF);
    d1 = (UINT8)((msg >> 8) & 0x7F);
    d2 = (UINT8)((msg >> 16) & 0x7F);
    ch = status & 0x0F;
    type = status & 0xF0;

    switch (type) {
    case 0x90: // Note On
        if (d2 > 0) tsf_channel_note_on(g_tsf, ch, d1, d2 / 127.0f);
        else        tsf_channel_note_off(g_tsf, ch, d1);
        break;
    case 0x80: // Note Off
        tsf_channel_note_off(g_tsf, ch, d1);
        break;
    case 0xC0: // Program Change
        tsf_channel_set_presetnumber(g_tsf, ch, d1, 0);
        break;
    case 0xB0: // Control Change
        if (d1 == 7)       tsf_channel_set_volume(g_tsf, ch, d2 / 127.0f);
        else if (d1 == 10) tsf_channel_set_pan(g_tsf, ch, d2 / 127.0f);
        break;
    case 0xE0: { // Pitch Bend
        int bend = ((d2 << 7) | d1) - 8192;
        tsf_channel_set_pitchwheel(g_tsf, ch, bend + 8192);
        break;
    }
    default: break;
    }
}
#endif

#if defined(VERMOUTH_LIB)
extern MIDIMOD vermouth_module;

const char cmmidi_vermouth[] = "VERMOUTH";
#endif

#define	MIDI_RESETWAIT	80000

const char cmmidi_midiout_device[] = "MIDI-OUT device";
const char cmmidi_midiin_device[] = "MIDI-IN device";

#define MIDIOUTS(a, b, c)	(((c) << 16) + (b << 8) + (a))
#define MIDIOUTS2(a)		((a)[0] + ((a)[1] << 8))
#define MIDIOUTS3(a)		((a)[0] + ((a)[1] << 8) + ((a)[2] << 16))

const char *cmmidi_mdlname[] = {
	"MT-32",	"CM-32L",	"CM-64",
	"CM-300",	"CM-500(LA)",	"CM-500(GS)",
	"SC-55",	"SC-88",	"LA",
	"GM",		"GS",		"XG"
};

static const UINT8 EXCV_MTRESET[] = {
	0xfe, 0xfe, 0xfe
};
static const UINT8 EXCV_GMRESET[] = {
	0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7
};
static const UINT8 EXCV_GSRESET[] = {
	0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7
};
static const UINT8 EXCV_XGRESET[] = {
	0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e, 0x00, 0xf7
};
static const UINT8 EXCV_GMVOLUME[] = {
	0xf0, 0x7f, 0x7f, 0x04, 0x01, 0x00, 0x00, 0xf7
};

enum {
	MIDI_EXCLUSIVE		= 0xf0,
	MIDI_TIMECODE		= 0xf1,
	MIDI_SONGPOS		= 0xf2,
	MIDI_SONGSELECT		= 0xf3,
	MIDI_TUNEREQUEST	= 0xf6,
	MIDI_EOX		= 0xf7,
	MIDI_TIMING		= 0xf8,
	MIDI_START		= 0xfa,
	MIDI_CONTINUE		= 0xfb,
	MIDI_STOP		= 0xfc,
	MIDI_ACTIVESENSE	= 0xfe,
	MIDI_SYSTEMRESET	= 0xff
};

enum {
	MIDI_BUFFER		= (1 << 10),
	MIDIIN_MAX		= 4,

	CMMIDI_MIDIOUT		= 0x01,
	CMMIDI_MIDIIN		= 0x02,
	CMMIDI_MIDIINSTART	= 0x04,
	CMMIDI_VERMOUTH		= 0x08,
    CMMIDI_TSF = 0x10, 

	MIDICTRL_READY		= 0,
	MIDICTRL_2BYTES,
	MIDICTRL_3BYTES,
	MIDICTRL_EXCLUSIVE,
	MIDICTRL_TIMECODE,
	MIDICTRL_SYSTEM
};



typedef struct {
	UINT8	prog;
	UINT8	press;
	UINT16	bend;
	UINT8	ctrl[28];
} _MIDICH, *MIDICH;

struct _cmmidi {
	int		opened;
	void		(*outfn)(CMMIDI self, UINT32 msg, UINT cnt);
	int		hmidiin;
	int		hmidiout;
	struct timeval	hmidiout_nextstart;
	MIDIHDL		vermouth;

	UINT		midictrl;
	UINT		midisyscnt;
	UINT		mpos;

	UINT8		midilast;
	UINT8		midiexcvwait;
	UINT8		midimodule;

	UINT8		buffer[MIDI_BUFFER];
	_MIDICH		mch[16];
	UINT8		excvbuf[MIDI_BUFFER];

	UINT8		def_en;
	MIMPIDEF	def;

	UINT		recvpos;
	UINT		recvsize;
	UINT8		recvbuf[MIDI_BUFFER];
	UINT8		midiinbuf[MIDI_BUFFER];

#if defined(VAEG_FIX)
	BYTE		rsflag;		// RS-232C bit5..RTS bit1..DTR
							// ToDo: STATSAVEで保存するべき
#endif
};

static const UINT8 midictrltbl[] = {
	0, 1, 5, 7, 10, 11, 64,
	65, 66, 67, 84, 91, 93,
	94,			// for SC-88
	71, 72, 73, 74		// for XG
};

static UINT8 midictrlindex[128];


// ----

#if defined(_WIN32) && !defined(__LIBRETRO__)
static HMIDIOUT
#else
static int
#endif
getmidiout(const UINT device, const char *midiout)
{
#if defined(_WIN32) && !defined(__LIBRETRO__)
	MMRESULT ret;
	HMIDIOUT hmidiout = NULL;
	UINT device_num = MIDI_MAPPER;
#else
	int hmidiout = -1;
#endif
	char* devfile = NULL;

#if !defined(__LIBRETRO__) && !defined(EMSCRIPTEN)
#if defined(SUPPORT_SMPU98)
	switch(device) {
	case COMCREATE_MPU98II:
		devfile = np2oscfg.MIDIDEV[0];
		break;
	case COMCREATE_SMPU98_A:
		devfile = np2oscfg.MIDIDEVA[0];
		break;
	case COMCREATE_SMPU98_B:
		devfile = np2oscfg.MIDIDEVB[0];
		break;
	}
#else
	devfile = np2oscfg.MIDIDEV[0];
#endif

	if (midiout && midiout[0] != '\0') {
		if ((!milstr_cmp(midiout, cmmidi_midiout_device))
		 && (devfile[0] != '\0')) {
#if defined(_WIN32)
			ret = midiOutOpen(&hmidiout, device_num, NULL, NULL, CALLBACK_NULL);
			if (ret != MMSYSERR_NOERROR) {
#else
			hmidiout = open(devfile, O_WRONLY | O_NONBLOCK);
			if (hmidiout < 0) {
#endif
				perror("getmidiout");
			}
		}
	}
#else	/* __LIBRETRO__ */
	if(np2oscfg.mpu.direct)
		hmidiout = 0;
#endif	/* __LIBRETRO__ */
	return hmidiout;
}

#if defined(_WIN32) && !defined(__LIBRETRO__)
static HMIDIIN
#else
static int
#endif
getmidiin(const UINT device, const char *midiin)
{
#if defined(_WIN32) && !defined(__LIBRETRO__)
	MMRESULT ret;
	HMIDIIN hmidiin = NULL;
	UINT device_num = MIDI_MAPPER;
#else
	int hmidiin = -1;
#endif

	if (midiin && midiin[0] != '\0') {
#if !defined(__LIBRETRO__) && !defined(EMSCRIPTEN)
		if ((!milstr_cmp(midiin, cmmidi_midiin_device))
		 && (np2oscfg.MIDIDEV[1][0] != '\0')) {
#if defined(_WIN32)
			ret = midiInOpen(&hmidiin, device_num, NULL, NULL, CALLBACK_NULL);
			if (ret != MMSYSERR_NOERROR) {
#else
			hmidiin = open(np2oscfg.MIDIDEV[1], O_RDONLY | O_NONBLOCK);
			if (hmidiin < 0) {
#endif
				perror("getmidiin");
			}
		}
#endif	/* __LIBRETRO__ */
	}
	return hmidiin;
}

static UINT
module2number(const char *module)
{
	int i;

	for (i = 0; i < NELEMENTS(cmmidi_mdlname); i++) {
		if (milstr_extendcmp(module, cmmidi_mdlname[i])) {
			return i;
		}
	}
	return MIDI_OTHER;
}

#if defined(__LIBRETRO__)
struct retro_midi_interface *retro_midi_interface;
UINT64 Midi_write_time;
#endif	/* __LIBRETRO__ */

static INLINE void 
midi_write(CMMIDI midi, const UINT8 *cmd, UINT cnt)
{
	struct timeval ct;
	int ds, du;
	int rv;
	UINT i;

	for (;;) {
		gettimeofday(&ct, NULL);
		ds = ct.tv_sec - midi->hmidiout_nextstart.tv_sec;
		if (ds > 0)
			break;
		du = ct.tv_usec - midi->hmidiout_nextstart.tv_usec;
		if ((ds == 0) && (du >= 0))
			break;
	}

	for (i = 0; i < cnt; i++) {
		do {
#if defined(__LIBRETRO__)
			if (retro_midi_interface && retro_midi_interface->output_enabled()) {
				UINT64 current_time = CPU_CLOCK + CPU_BASECLOCK - CPU_REMCLOCK;
				UINT64 delta_time;
				if (Midi_write_time == 0)
					Midi_write_time = current_time;
				delta_time = (UINT64)((1.0 / (pccore.baseclock * pccore.multiple)) * (current_time - Midi_write_time) * 1000000);
				Midi_write_time = current_time;
				if (delta_time > 0xFFFFFFFF)
					delta_time = 0;
				if(retro_midi_interface->write(cmd[i], (uint32_t)delta_time))
					rv = 1;
				else
					rv = 0;
			}
#else	/* __LIBRETRO__ */
			rv = write(midi->hmidiout, cmd + i, 1);
#endif	/* __LIBRETRO__ */
		} while (rv != 1);
	}

	gettimeofday(&midi->hmidiout_nextstart, NULL);
	midi->hmidiout_nextstart.tv_usec += np2oscfg.MIDIWAIT * cnt;
	if ((memcmp(cmd, EXCV_GMRESET, sizeof(EXCV_GMRESET)) == 0)
	 || (memcmp(cmd, EXCV_GSRESET, sizeof(EXCV_GSRESET)) == 0)
	 || (memcmp(cmd, EXCV_XGRESET, sizeof(EXCV_XGRESET)) == 0)
	 || (memcmp(cmd, EXCV_MTRESET, sizeof(EXCV_MTRESET)) == 0)) {
		midi->hmidiout_nextstart.tv_usec += MIDI_RESETWAIT;
	}
	while (midi->hmidiout_nextstart.tv_usec >= 1000000) {
		midi->hmidiout_nextstart.tv_usec -= 1000000;
		midi->hmidiout_nextstart.tv_sec++;
	}
}

#if 1
#define	waitlastexclusiveout(midip)	midip->midiexcvwait = 0
#else
static void
waitlastexclusiveout(CMMIDI midi)
{
	struct timeval ct;
	int ds, du;

	if (midi->midiexcvwait) {
		for (;;) {
			gettimeofday(&ct, NULL);
			ds = ct.tv_sec - midi->hmidiout_nextstart.tv_sec;
			if (ds > 0)
				break;
			du = ct.tv_usec - midi->hmidiout_nextstart.tv_usec;
			if ((ds == 0) && (du >= 0))
				break;
		}
		midi->midiexcvwait = 0;
	}
}
#endif

static void
sendexclusive(CMMIDI midi, const UINT8 *buf, UINT leng)
{

	CopyMemory(midi->excvbuf, buf, leng);
	midi_write(midi, midi->excvbuf, leng);
	midi->midiexcvwait = 1;
}

static void
midiout_none(CMMIDI midi, UINT32 msg, UINT cnt)
{

	/* Nothing to do */
}

static void
midiout_device(CMMIDI midi, UINT32 msg, UINT cnt)
{
	UINT8 buf[3];
	UINT i;

	for (i = 0; i < cnt; i++, msg >>= 8) {
		buf[i] = msg & 0xff;
	}
	waitlastexclusiveout(midi);
	midi_write(midi, buf, cnt);
}

#if defined(VERMOUTH_LIB)
static void
midiout_vermouth(CMMIDI midi, UINT32 msg, UINT cnt)
{

	sound_sync();
	midiout_shortmsg(midi->vermouth, msg);
}

static void SOUNDCALL
vermouth_getpcm(MIDIHDL hdl, SINT32 *pcm, UINT count)
{
	const SINT32 *ptr;
	UINT size;

	while (count) {
		size = count;
		ptr = midiout_get(hdl, &size);
		if (ptr == NULL) {
			break;
		}
		count -= size;
		do {
			pcm[0] += ptr[0];
			pcm[1] += ptr[1];
			ptr += 2;
			pcm += 2;
		} while (--size);
	}
}
#endif

#ifdef USE_TSF_MIDI
static void SOUNDCALL
tsf_getpcm(MIDIHDL hdl, SINT32 *pcm, UINT count)
{
    static float tmp[4096 * 2];
    UINT remain = count;
    SINT32 *out = pcm;
    (void)hdl;
    if(g_tsf == NULL) return;
    while (remain > 0) {
        UINT n = remain > 4096 ? 4096 : remain;
        tsf_render_float(g_tsf, tmp, (int)n, 0);
        for (UINT i = 0; i < n * 2; i++)
            out[i] += (SINT32)(tmp[i] * 32767.0f * 65536.0f);
        out += n * 2; remain -= n;
    }
}
#endif

static void
midireset(CMMIDI midi)
{
	const UINT8 *excv;
	UINT excvsize;
	UINT8 work[4];

	switch (midi->midimodule) {
	case MIDI_GM:
		excv = EXCV_GMRESET;
		excvsize = sizeof(EXCV_GMRESET);
		break;

	case MIDI_CM300:
	case MIDI_CM500GS:
	case MIDI_SC55:
	case MIDI_SC88:
	case MIDI_GS:
		excv = EXCV_GSRESET;
		excvsize = sizeof(EXCV_GSRESET);
		break;

	case MIDI_XG:
		excv = EXCV_XGRESET;
		excvsize = sizeof(EXCV_XGRESET);
		break;

	case MIDI_MT32:
	case MIDI_CM32L:
	case MIDI_CM64:
	case MIDI_CM500LA:
	case MIDI_LA:
		excv = EXCV_MTRESET;
		excvsize = sizeof(EXCV_MTRESET);
		break;

	default:
		excv = NULL;
		excvsize = 0;
		break;
	}
	if (excv) {
		if (midi->opened & CMMIDI_MIDIOUT) {
			waitlastexclusiveout(midi);
			sendexclusive(midi, excv, excvsize);
		}
#if defined(VERMOUTH_LIB)
		else if (midi->opened & CMMIDI_VERMOUTH) {
			midiout_longmsg(midi->vermouth, excv, excvsize);
		}
#endif
	}

	work[1] = 0x7b;
	work[2] = 0x00;
	for (work[0] = 0xb0; work[0] < 0xc0; work[0]++) {
		//keydisp_midi(work);
		(*midi->outfn)(midi, MIDIOUTS3(work), 3);
	}
}

static void
midisetparam(CMMIDI midi)
{
	MIDICH mch;
	UINT i, j;

	mch = midi->mch;
	sound_sync();
	for (i = 0; i < 16; i++, mch++) {
		if (mch->press != 0xff) {
			(*midi->outfn)(midi, MIDIOUTS(0xa0+i, mch->press, 0),3);
		}
		if (mch->bend != 0xffff) {
			(*midi->outfn)(midi, (mch->bend << 8) + 0xe0+i, 3);
		}
		for (j = 0; j < sizeof(midictrltbl) / sizeof(UINT8); j++) {
			if (mch->ctrl[j+1] != 0xff) {
				(*midi->outfn)(midi, MIDIOUTS(0xb0+i, midictrltbl[j], mch->ctrl[j+1]), 3);
			}
		}
		if (mch->prog != 0xff) {
			(*midi->outfn)(midi, MIDIOUTS(0xc0+i, mch->prog, 0), 3);
		}
	}
}


// ----

static UINT
midiread(COMMNG self, UINT8 *data)
{
	CMMIDI midi = (CMMIDI)(self + 1);

	if (midi->recvsize > 0) {
		midi->recvsize--;
		*data = midi->recvbuf[midi->recvpos];
		midi->recvpos = (midi->recvpos + 1) & (MIDI_BUFFER - 1);
		return 1;
	}
	return 0;
}

static UINT
midiwrite(COMMNG self, UINT8 data)
{
	CMMIDI midi;
	MIDICH mch;
	int type;

	midi = (CMMIDI)(self + 1);
	switch (data) {
	case MIDI_TIMING:
	case MIDI_START:
	case MIDI_CONTINUE:
	case MIDI_STOP:
	case MIDI_ACTIVESENSE:
	case MIDI_SYSTEMRESET:
		return 1;
	}
	if (midi->midictrl == MIDICTRL_READY) {
		if (data & 0x80) {
			midi->mpos = 0;
			switch (data & 0xf0) {
			case 0xc0:
			case 0xd0:
				midi->midictrl = MIDICTRL_2BYTES;
				midi->midilast = data;
				break;

			case 0x80:
			case 0x90:
			case 0xa0:
			case 0xb0:
			case 0xe0:
				midi->midictrl = MIDICTRL_3BYTES;
				midi->midilast = data;
				break;

			default:
				switch (data) {
				case MIDI_EXCLUSIVE:
					midi->midictrl = MIDICTRL_EXCLUSIVE;
					break;

				case MIDI_TIMECODE:
					midi->midictrl = MIDICTRL_TIMECODE;
					break;

				case MIDI_SONGPOS:
					midi->midictrl = MIDICTRL_SYSTEM;
					midi->midisyscnt = 3;
					break;

				case MIDI_SONGSELECT:
					midi->midictrl = MIDICTRL_SYSTEM;
					midi->midisyscnt = 2;
					break;

				case MIDI_TUNEREQUEST:
					midi->midictrl = MIDICTRL_SYSTEM;
					midi->midisyscnt = 1;
					break;

#if 0
				case MIDI_EOX:
#endif
				default:
					return(1);
				}
				break;
			}
		} else { /* Key-onのみな気がしたんだけど忘れた… */
			/* running status */
			midi->buffer[0] = midi->midilast;
			midi->mpos = 1;
			switch (midi->midilast & 0xf0)
			{
				case 0xc0:
				case 0xd0:
				midi->midictrl = MIDICTRL_2BYTES;
					break;

				case 0x80:
				case 0x90:
				case 0xa0:
				case 0xb0:
				case 0xe0:
				midi->midictrl = MIDICTRL_3BYTES;
					break;
				default:
					return 1;
			}
		}
	}
	midi->buffer[midi->mpos] = data;
	midi->mpos++;

	switch (midi->midictrl) {
	case MIDICTRL_2BYTES:
		if (midi->mpos >= 2) {
			midi->buffer[1] &= 0x7f;
			mch = midi->mch + (midi->buffer[0] & 0xf);
			switch (midi->buffer[0] & 0xf0) {
			case 0xa0:
				mch->press = midi->buffer[1];
				break;

			case 0xc0:
				if (midi->def_en) {
					type = midi->def.ch[midi->buffer[0] & 0x0f];
					if (type < MIMPI_RHYTHM) {
						midi->buffer[1] = midi->def.map[type][midi->buffer[1]];
					}
				}
				mch->prog = midi->buffer[1];
				break;
			}
			//keydisp_midi(midi->buffer);
			(*midi->outfn)(midi, MIDIOUTS2(midi->buffer), 2);
			midi->midictrl = MIDICTRL_READY;
			return 2;
		}
		break;

	case MIDICTRL_3BYTES:
		if (midi->mpos >= 3) {
			midi->buffer[1] &= 0x7f;
			midi->buffer[2] &= 0x7f;
			mch = midi->mch + (midi->buffer[0] & 0xf);
			switch (midi->buffer[0] & 0xf0) {
			case 0xb0:
				if (midi->buffer[1] == 123) {
					mch->press = 0;
					mch->bend = 0x4000;
					mch->ctrl[1+1] = 0;	// Modulation
					mch->ctrl[5+1] = 127;	// Explession
					mch->ctrl[6+1] = 0;	// Hold
					mch->ctrl[7+1] = 0;	// Portament
					mch->ctrl[8+1] = 0;	// Sostenute
					mch->ctrl[9+1] = 0;	// Soft
				} else {
					mch->ctrl[midictrlindex[midi->buffer[1]]] = midi->buffer[2];
				}
				break;

			case 0xe0:
				mch->bend = LOADINTELWORD(midi->buffer + 1);
				break;
			}
			//keydisp_midi(midi->buffer);
			(*midi->outfn)(midi, MIDIOUTS3(midi->buffer), 3);
			midi->midictrl = MIDICTRL_READY;
			return 3;
		}
		break;

	case MIDICTRL_EXCLUSIVE:
		if (data == MIDI_EOX) {
			if (midi->opened & CMMIDI_MIDIOUT) {
				waitlastexclusiveout(midi);
				sendexclusive(midi, midi->buffer, midi->mpos);
			}
#if defined(VERMOUTH_LIB)
			else if (midi->opened & CMMIDI_VERMOUTH) {
				midiout_longmsg(midi->vermouth, midi->buffer, midi->mpos);
			}
#endif
			midi->midictrl = MIDICTRL_READY;
			return midi->mpos;
		} else if (midi->mpos >= MIDI_BUFFER) {	// おーばーふろー
			midi->midictrl = MIDICTRL_READY;
		}
		break;

	case MIDICTRL_TIMECODE:
		if (midi->mpos >= 2) {
			if ((data == 0x7e) || (data == 0x7f)) {
				// exclusiveと同じでいい筈…
				midi->midictrl = MIDICTRL_EXCLUSIVE;
			} else {
				midi->midictrl = MIDICTRL_READY;
				return 2;
			}
		}
		break;

	case MIDICTRL_SYSTEM:
		if (midi->mpos >= midi->midisyscnt) {
			midi->midictrl = MIDICTRL_READY;
			return midi->midisyscnt;
		}
		break;
	}
	return 0;
}

static UINT8
midigetstat(COMMNG self)
{

	return 0x00;
}

static INTPTR
midimsg(COMMNG self, UINT msg, INTPTR param)
{
	CMMIDI midi;
	COMFLAG	flag;

	midi = (CMMIDI)(self + 1);
	switch (msg) {
	case COMMSG_MIDIRESET:
		midireset(midi);
		return 1;

	case COMMSG_SETFLAG:
		flag = (COMFLAG)param;
		if ((flag) &&
		    (flag->size == sizeof(_COMFLAG) + sizeof(midi->mch)) &&
		    (flag->sig == COMSIG_MIDI)) {
			CopyMemory(midi->mch, flag + 1, sizeof(midi->mch));
			midisetparam(midi);
			return 1;
		}
		break;

	case COMMSG_GETFLAG:
		flag = (COMFLAG)_MALLOC(sizeof(_COMFLAG) + sizeof(midi->mch), "MIDI FLAG");
		if (flag) {
			flag->size = sizeof(_COMFLAG) + sizeof(midi->mch);
			flag->sig = COMSIG_MIDI;
			flag->ver = 0;
			flag->param = 0;
			CopyMemory(flag + 1, midi->mch, sizeof(midi->mch));
			return (INTPTR)flag;
		}
		break;
	}
	return 0;
}

static void
midirelease(COMMNG self)
{
	CMMIDI midi;

	midi = (CMMIDI)(self + 1);
	if (midi->opened & CMMIDI_MIDIIN) {
		if (midi->opened & CMMIDI_MIDIINSTART) {
			/* XXX */
		}
		close(midi->hmidiin);
	}
	if (midi->opened & CMMIDI_MIDIOUT) {
		waitlastexclusiveout(midi);
		close(midi->hmidiout);
	}
#if defined(VERMOUTH_LIB)
	if (midi->opened & CMMIDI_VERMOUTH) {
		midiout_destroy(midi->vermouth);
	}
#endif

#ifdef USE_TSF_MIDI
    if (midi->opened & CMMIDI_TSF) {
        
    }
#endif

	_MFREE(self);


}


// ----

#ifdef USE_TSF_MIDI

// 与 cmmidi_initailize 同级的全局状态
static BOOL    g_tsf_inited = FALSE;     // 一次性初始化标记
static char    g_tsf_sf2_path[PATH_MAX]; // 实际使用的 SF2 路径，便于日志

// 候选 SF2 路径：环境变量优先，其次 Termux 默认路径
static const char* tsf_default_sf2_path(void)
{
    const char *env = getenv("NP2_TSF_SF2");
    if (env && env[0] != '\0') return env;
    return "/sdcard/SoundFonts/8Rock11e.sf2";
}

// 检查文件是否存在且可读
static BOOL tsf_file_exists(const char *path)
{
    struct stat st;
    if (!path || path[0] == '\0') return FALSE;
    if (stat(path, &st) != 0) return FALSE;
    return S_ISREG(st.st_mode);
}

// 尝试加载 SF2；成功返回 TRUE，失败不致命
static BOOL tsf_try_load(const char *path)
{
    if (g_tsf != NULL) return TRUE;
    if (!tsf_file_exists(path)) return FALSE;

    g_tsf = tsf_load_filename(path);
    if (g_tsf == NULL) return FALSE;

    // 与 Vermouth 的 512 帧缓冲对齐；输出格式由 soundmng 决定，这里给默认值
    tsf_set_output(g_tsf, TSF_STEREO_INTERLEAVED, np2cfg.samplingrate, 0);

    // 记录实际路径
    strncpy(g_tsf_sf2_path, path, sizeof(g_tsf_sf2_path) - 1);
    g_tsf_sf2_path[sizeof(g_tsf_sf2_path) - 1] = '\0';
    return TRUE;
}

// 与 cmmidi_initailize 并列的一次性初始化
void cmtsf_initialize(void)
{
    if (g_tsf_inited) return;
    g_tsf_inited = TRUE;

    g_tsf = NULL;
    g_tsf_sf2_path[0] = '\0';

    // 预加载：成功则后续 cmmidi_create 直接复用；
    // 失败不报错，留给 cmmidi_create 再试一次（环境变量可能在那之前才设置）
    (void)tsf_try_load(tsf_default_sf2_path());
}

// 供 cmmidi_create / midirelease 调用
tsf* cmtsf_get_handle(void)
{
    if (g_tsf == NULL) {
        // 兜底重试：环境变量可能在 initialize 之后才被设置
        (void)tsf_try_load(tsf_default_sf2_path());
    }
    return g_tsf;
}

void cmtsf_shutdown(void)
{
    if (g_tsf != NULL) {
        tsf_close(g_tsf);
        g_tsf = NULL;
    }
    g_tsf_inited = FALSE;
    g_tsf_sf2_path[0] = '\0';
}

#endif // USE_TSF_MIDI

void
cmmidi_initailize(void)
{
	UINT i;

	ZeroMemory(midictrlindex, sizeof(midictrlindex));
	for (i = 0; i < sizeof(midictrltbl) / sizeof(UINT8); i++) {
		midictrlindex[midictrltbl[i]] = (UINT8)(i + 1);
	}
	midictrlindex[32] = 1;
}

COMMNG
cmmidi_create(const UINT device, const char *midiout, const char *midiin, const char *module)
{
	COMMNG ret;
	CMMIDI midi;
	void (*outfn)(CMMIDI midi, UINT32 msg, UINT cnt);
#if defined(_WIN32) && !defined(__LIBRETRO__)
	HMIDIOUT hmidiout;
	HMIDIIN  hmidiin;
#else
	int hmidiout;
	int hmidiin;
#endif
#if defined(VERMOUTH_LIB)
	MIDIHDL vermouth = NULL;
#endif
	int opened = 0;

	/* MIDI-IN */
	hmidiin = getmidiin(device, midiin);
#if defined(_WIN32) && !defined(__LIBRETRO__)
	if (hmidiin != NULL) {
#else
	if (hmidiin >= 0) {
#endif
		opened |= CMMIDI_MIDIIN;
	}

	/* MIDI-OUT */
	outfn = midiout_none;
	hmidiout = getmidiout(device, midiout);
#if defined(_WIN32) && !defined(__LIBRETRO__)
	if (hmidiout != NULL) {
#else
	if (hmidiout >= 0) {
#endif
		outfn = midiout_device;
		opened |= CMMIDI_MIDIOUT;
	}
#if defined(VERMOUTH_LIB)
	else if (!milstr_cmp(midiout, cmmidi_vermouth)) {
		vermouth = midiout_create(vermouth_module, 512);
		if (vermouth != NULL) {
			outfn = midiout_vermouth;
			opened |= CMMIDI_VERMOUTH;
		}
	}
#endif

#ifdef USE_TSF_MIDI
    

    if (!milstr_cmp(midiout, "TSF")) {
        tsf *hdl = cmtsf_get_handle();   // 懒加载 + 统一路径
        if (hdl != NULL) {
            outfn = midiout_tsf;
            opened |= CMMIDI_TSF;
            static BOOL g_tsf_registered = FALSE;
            if (!g_tsf_registered) {
    sound_streamregist((void *)hdl, (SOUNDCB)tsf_getpcm);
    g_tsf_registered = TRUE;
                    }
        }
    }
    
#endif

	if (!opened) {
		goto cmcre_err1;
	}
	ret = (COMMNG)_MALLOC(sizeof(_COMMNG) + sizeof(_CMMIDI), "MIDI");
	if (ret == NULL) {
		goto cmcre_err2;
	}
	ret->connect = COMCONNECT_MIDI;
	ret->read = midiread;
	ret->write = midiwrite;
	ret->getstat = midigetstat;
	ret->msg = midimsg;
	ret->release = midirelease;

	midi = (CMMIDI)(ret + 1);
	ZeroMemory(midi, sizeof(_CMMIDI));
	midi->opened = opened;
	midi->outfn = outfn;
	midi->midictrl = MIDICTRL_READY;
	midi->hmidiout = hmidiout;
	if (opened & CMMIDI_MIDIOUT) {
		gettimeofday(&midi->hmidiout_nextstart, NULL);
	}
#if defined(VERMOUTH_LIB)
	midi->vermouth = vermouth;
	if (opened & CMMIDI_VERMOUTH) {
		sound_streamregist((void *)vermouth, (SOUNDCB)vermouth_getpcm);
	}
#endif
	midi->midilast = 0x80;
	midi->midimodule = (UINT8)module2number(module);
	FillMemory(midi->mch, sizeof(midi->mch), 0xff);
	return ret;

cmcre_err2:
	if (opened & CMMIDI_MIDIIN) {
		if (hmidiin >= 0) {
#if defined(_WIN32) && !defined(__LIBRETRO__)
			midiInReset(hmidiin);
			midiInClose(hmidiin);
#else
			close(hmidiin);
#endif
		}
	}
	if (opened & CMMIDI_MIDIOUT) {
		if (hmidiout >= 0) {
#if defined(_WIN32) && !defined(__LIBRETRO__)
			midiOutReset(hmidiout);
			midiOutClose(hmidiout);
#else
			close(hmidiout);
#endif
		}
	}
#if defined(VERMOUTH_LIB)
	if (opened & CMMIDI_VERMOUTH) {
		midiout_destroy(vermouth);
	}
#endif
cmcre_err1:
	return NULL;
}


// ---- midiin callback
