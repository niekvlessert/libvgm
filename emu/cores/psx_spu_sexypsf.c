#include <stdlib.h>
#include <string.h>

#include "../../stdtype.h"
#include "../EmuStructs.h"
#include "../SoundDevs.h"
#include "../EmuHelper.h"
#include "../snddef.h"
#include "psx_spu_sexypsf.h"
#ifdef INLINE
#undef INLINE
#endif
#include "psx_spu/psx_spu_core.h"

#define PSX_SPU_RAM_SIZE (512 * 1024)
#define FCC_SPSF 0x53505346

typedef struct _psx_spu_sexypsf
{
	DEV_DATA _devData;
	UINT8 initialized;
	PSXSEXY_SPU_STATE state;
} PSX_SPU_SEXYPSF;

static PSXSEXY_SPU_STATE* psxsexy_active_state = NULL;

void sexyd_update(unsigned char* buffer, long bytes)
{
	(void)buffer;
	(void)bytes;
}

void SPUirq(void)
{
}

int psx_spu_log_open(const char* path) { (void)path; return -1; }
void psx_spu_log_init_from_env(void) {}
int psx_spu_log_enabled(void) { return 0; }
void psx_spu_log_shutdown(void) {}
void psx_spu_log_add_samples(u32 samples) { (void)samples; }
void psx_spu_log_reg_write(u32 reg, u16 value) { (void)reg; (void)value; }
void psx_spu_log_ram_write(u32 address, const u8* data, u32 size)
{
	(void)address;
	(void)data;
	(void)size;
}

#define SPUinit psxsexy_SPUinit
#define SPUopen psxsexy_SPUopen
#define SPUclose psxsexy_SPUclose
#define SPUshutdown psxsexy_SPUshutdown
#define SPUsetlength psxsexy_SPUsetlength
#define SPUasync psxsexy_SPUasync
#define SPUendflush psxsexy_SPUendflush
#define SPUwriteRegister psxsexy_SPUwriteRegister
#define SPUreadRegister psxsexy_SPUreadRegister
#define sexy_seek psxsexy_seek
#define sexy_stop psxsexy_stop
#define PSXSEXY_EXTERNAL_STATE
#define PSXSEXY_STATE_PTR psxsexy_active_state
#include "psx_spu/spu.c"
#undef PSXSEXY_STATE_PTR
#undef PSXSEXY_EXTERNAL_STATE
#undef SPUinit
#undef SPUopen
#undef SPUclose
#undef SPUshutdown
#undef SPUsetlength
#undef SPUasync
#undef SPUendflush
#undef SPUwriteRegister
#undef SPUreadRegister
#undef sexy_seek
#undef sexy_stop
#undef regArea
#undef spuMem
#undef spuMemC
#undef pSpuIrq
#undef pSpuBuffer
#undef iVolume
#undef s_chan
#undef rvb
#undef dwNoiseVal
#undef spuCtrl
#undef spuStat
#undef spuIrq
#undef spuAddr
#undef bSPUIsOpen
#undef pS
#undef sampcount
#undef decaybegin
#undef decayend
#undef seektime
#undef poo
#undef downbuf
#undef upbuf
#undef dbpos
#undef ubpos

static INT16 clamp16(INT32 value)
{
	if (value < -32768)
		return -32768;
	if (value > 32767)
		return 32767;
	return (INT16)value;
}

static void psxsexy_state_select(PSXSEXY_SPU_STATE* state)
{
	psxsexy_active_state = state;
}

static void psxsexy_state_make_fresh(PSXSEXY_SPU_STATE* state)
{
	psxsexy_state_select(state);
	if (state->bSPUIsOpen)
		psxsexy_SPUclose();
	memset(state, 0, sizeof(*state));
	psxsexy_state_select(state);
	psxsexy_SPUinit();
	psxsexy_SPUopen();
	psxsexy_SPUsetlength(~0, 0);
}

static void psxsexy_state_close(PSXSEXY_SPU_STATE* state)
{
	psxsexy_state_select(state);
	if (state->bSPUIsOpen)
		psxsexy_SPUclose();
	if (psxsexy_active_state == state)
		psxsexy_active_state = NULL;
}

static void psxsexy_state_update_one(PSXSEXY_SPU_STATE* state, DEV_SMPL* left, DEV_SMPL* right)
{
	s16* out;
	psxsexy_state_select(state);
	state->pS = (s16*)state->pSpuBuffer;
	psxsexy_SPUasync(384);
	out = (s16*)state->pSpuBuffer;
	*left = clamp16(out[0] / 8);
	*right = clamp16(out[1] / 8);
}

static void psxsexy_state_write_register(PSXSEXY_SPU_STATE* state, UINT16 offset, UINT16 data)
{
	psxsexy_state_select(state);
	psxsexy_SPUwriteRegister(0x1f801c00u + offset, data);
}

static void psxsexy_state_write_ram(PSXSEXY_SPU_STATE* state, UINT32 offset, UINT32 length, const UINT8* data)
{
	if (! length)
		return;
	psxsexy_state_select(state);
	offset &= PSX_SPU_RAM_SIZE - 1;
	while (length)
	{
		UINT32 chunk = PSX_SPU_RAM_SIZE - offset;
		if (chunk > length)
			chunk = length;
		memcpy(state->spuMemC + offset, data, chunk);
		data += chunk;
		length -= chunk;
		offset = 0;
	}
}

static void psx_spu_sexypsf_make_fresh(PSX_SPU_SEXYPSF* chip)
{
	psxsexy_state_make_fresh(&chip->state);
	chip->initialized = 1;
}

static void psx_spu_sexypsf_reset(void* info)
{
	PSX_SPU_SEXYPSF* chip;
	chip = (PSX_SPU_SEXYPSF*)info;
	psx_spu_sexypsf_make_fresh(chip);
}

static void psx_spu_sexypsf_stop(void* info)
{
	PSX_SPU_SEXYPSF* chip;
	chip = (PSX_SPU_SEXYPSF*)info;
	psxsexy_state_close(&chip->state);
	free(info);
}

static void psx_spu_sexypsf_update(void* info, UINT32 samples, DEV_SMPL** outputs)
{
	UINT32 i;
	PSX_SPU_SEXYPSF* chip;
	chip = (PSX_SPU_SEXYPSF*)info;
	if (! chip->initialized)
	{
		memset(outputs[0], 0, samples * sizeof(DEV_SMPL));
		memset(outputs[1], 0, samples * sizeof(DEV_SMPL));
		return;
	}
	for (i = 0; i < samples; i ++)
		psxsexy_state_update_one(&chip->state, &outputs[0][i], &outputs[1][i]);
}

static void psx_spu_sexypsf_w(void* info, UINT16 offset, UINT16 data)
{
	PSX_SPU_SEXYPSF* chip;
	chip = (PSX_SPU_SEXYPSF*)info;
	if (! chip->initialized)
		return;
	psxsexy_state_write_register(&chip->state, offset, data);
}

static void psx_spu_sexypsf_write_ram(void* info, UINT32 offset, UINT32 length, const UINT8* data)
{
	PSX_SPU_SEXYPSF* chip;
	chip = (PSX_SPU_SEXYPSF*)info;
	if (! chip->initialized)
		return;
	psxsexy_state_write_ram(&chip->state, offset, length, data);
}

static UINT8 device_start_psx_spu_sexypsf(const DEV_GEN_CFG* cfg, DEV_INFO* retDevInf)
{
	PSX_SPU_SEXYPSF* chip;
	(void)cfg;
	chip = (PSX_SPU_SEXYPSF*)calloc(1, sizeof(PSX_SPU_SEXYPSF));
	if (chip == NULL)
		return 0xff;
	chip->_devData.chipInf = chip;
	INIT_DEVINF(retDevInf, &chip->_devData, 44100, &devDef_PSXSPU_SexyPSF);
	psx_spu_sexypsf_make_fresh(chip);
	return 0x00;
}

static DEVDEF_RWFUNC devFuncSexyPSF[] =
{
	{RWF_REGISTER | RWF_WRITE, DEVRW_A16D16, 0, psx_spu_sexypsf_w},
	{RWF_MEMORY | RWF_WRITE, DEVRW_BLOCK, 0, psx_spu_sexypsf_write_ram},
	{0x00, 0x00, 0, NULL}
};

DEV_DEF devDef_PSXSPU_SexyPSF =
{
	"PSX SPU", "sexypsf SPU", FCC_SPSF,
	device_start_psx_spu_sexypsf,
	psx_spu_sexypsf_stop,
	psx_spu_sexypsf_reset,
	psx_spu_sexypsf_update,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	devFuncSexyPSF
};

static const char* DeviceName(const DEV_GEN_CFG* devCfg)
{
	(void)devCfg;
	return "PSX SPU";
}

static UINT16 DeviceChannels(const DEV_GEN_CFG* devCfg)
{
	(void)devCfg;
	return 24;
}

static const char** DeviceChannelNames(const DEV_GEN_CFG* devCfg)
{
	(void)devCfg;
	return NULL;
}

static const DEVLINK_IDS* DeviceLinkIDs(const DEV_GEN_CFG* devCfg)
{
	(void)devCfg;
	return NULL;
}

const DEV_DECL sndDev_PSXSPU =
{
	DEVID_PSX_SPU,
	DeviceName,
	DeviceChannels,
	DeviceChannelNames,
	DeviceLinkIDs,
	{
		&devDef_PSXSPU_SexyPSF,
		NULL
	}
};
