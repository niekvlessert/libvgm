#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emu/EmuStructs.h"
#include "emu/SoundDevs.h"
#include "emu/SoundEmu.h"

#define FCC_SPSF 0x53505346

typedef void (*psx_write_reg_f)(void* info, UINT16 offset, UINT16 data);
typedef void (*psx_write_ram_f)(void* info, UINT32 offset, UINT32 length, const UINT8* data);

typedef struct _psx_funcs
{
	psx_write_reg_f write_reg;
	psx_write_ram_f write_ram;
} PSX_FUNCS;

static void init_cfg(DEV_GEN_CFG* cfg, UINT32 core)
{
	cfg->emuCore = core;
	cfg->srMode = DEVRI_SRMODE_NATIVE;
	cfg->flags = 0;
	cfg->clock = 44100;
	cfg->smplRate = 44100;
}

static int expect_start(UINT32 core, DEV_INFO* dev)
{
	DEV_GEN_CFG cfg;
	UINT8 ret;
	init_cfg(&cfg, core);
	ret = SndEmu_Start(DEVID_PSX_SPU, &cfg, dev);
	if (ret)
	{
		fprintf(stderr, "failed to start core %08x: %u\n", core, ret);
		return 1;
	}
	if (dev->devDef == NULL || dev->devDef->coreID != core)
	{
		fprintf(stderr, "started unexpected core\n");
		SndEmu_Stop(dev);
		return 1;
	}
	return 0;
}

static int get_psx_funcs(const DEV_INFO* dev, PSX_FUNCS* funcs)
{
	if (SndEmu_GetDeviceFunc(dev->devDef, RWF_REGISTER | RWF_WRITE, DEVRW_A16D16, 0, (void**)&funcs->write_reg))
	{
		fprintf(stderr, "failed to get PSX SPU register writer\n");
		return 1;
	}
	if (SndEmu_GetDeviceFunc(dev->devDef, RWF_MEMORY | RWF_WRITE, DEVRW_BLOCK, 0, (void**)&funcs->write_ram))
	{
		fprintf(stderr, "failed to get PSX SPU RAM writer\n");
		return 1;
	}
	return 0;
}

static void render(const DEV_INFO* dev, UINT32 samples, DEV_SMPL* left, DEV_SMPL* right)
{
	DEV_SMPL* outputs[2];
	outputs[0] = left;
	outputs[1] = right;
	memset(left, 0, samples * sizeof(DEV_SMPL));
	memset(right, 0, samples * sizeof(DEV_SMPL));
	dev->devDef->Update(dev->dataPtr, samples, outputs);
}

static int max_abs_output(const DEV_SMPL* left, const DEV_SMPL* right, UINT32 samples)
{
	UINT32 i;
	int peak;
	peak = 0;
	for (i = 0; i < samples; i ++)
	{
		int l;
		int r;
		l = left[i] < 0 ? -left[i] : left[i];
		r = right[i] < 0 ? -right[i] : right[i];
		if (l > peak)
			peak = l;
		if (r > peak)
			peak = r;
	}
	return peak;
}

static void configure_looping_voice(const DEV_INFO* dev, const PSX_FUNCS* funcs)
{
	static const UINT8 block[16] =
	{
		0x09, 0x03,
		0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77,
		0x77, 0x77, 0x77, 0x77, 0x77, 0x77
	};
	const UINT16 start = 0x0100;

	funcs->write_ram(dev->dataPtr, (UINT32)start * 8, sizeof(block), block);
	funcs->write_reg(dev->dataPtr, 0x0000, 0x3fff);
	funcs->write_reg(dev->dataPtr, 0x0002, 0x3fff);
	funcs->write_reg(dev->dataPtr, 0x0004, 0x1000);
	funcs->write_reg(dev->dataPtr, 0x0006, start);
	funcs->write_reg(dev->dataPtr, 0x0008, 0x000f);
	funcs->write_reg(dev->dataPtr, 0x000a, 0x0000);
	funcs->write_reg(dev->dataPtr, 0x000e, start);
	funcs->write_reg(dev->dataPtr, 0x0180, 0x3fff);
	funcs->write_reg(dev->dataPtr, 0x0182, 0x3fff);
	funcs->write_reg(dev->dataPtr, 0x01aa, 0xc000);
	funcs->write_reg(dev->dataPtr, 0x0188, 0x0001);
}

int main(void)
{
	DEV_GEN_CFG cfg;
	DEV_INFO spsf1;
	DEV_INFO spsf2;
	PSX_FUNCS funcs;
	DEV_SMPL left[2048];
	DEV_SMPL right[2048];
	int silent_peak;
	int voice_peak_a;
	int voice_peak_b;
	UINT8 ret;

	if (expect_start(FCC_SPSF, &spsf1))
		return 1;
	if (expect_start(FCC_SPSF, &spsf2))
	{
		SndEmu_Stop(&spsf1);
		return 1;
	}

	if (get_psx_funcs(&spsf2, &funcs))
	{
		SndEmu_Stop(&spsf2);
		SndEmu_Stop(&spsf1);
		return 1;
	}

	render(&spsf1, 256, left, right);
	silent_peak = max_abs_output(left, right, 256);
	if (silent_peak != 0)
	{
		fprintf(stderr, "fresh SPSF instance was not silent: peak=%d\n", silent_peak);
		SndEmu_Stop(&spsf2);
		SndEmu_Stop(&spsf1);
		return 1;
	}

	configure_looping_voice(&spsf2, &funcs);
	render(&spsf2, 2048, left, right);
	voice_peak_a = max_abs_output(left, right, 2048);
	if (voice_peak_a == 0)
	{
		fprintf(stderr, "configured SPSF instance produced silence\n");
		SndEmu_Stop(&spsf2);
		SndEmu_Stop(&spsf1);
		return 1;
	}

	render(&spsf1, 2048, left, right);
	silent_peak = max_abs_output(left, right, 2048);
	if (silent_peak != 0)
	{
		fprintf(stderr, "silent SPSF instance leaked state: peak=%d\n", silent_peak);
		SndEmu_Stop(&spsf2);
		SndEmu_Stop(&spsf1);
		return 1;
	}

	render(&spsf2, 2048, left, right);
	voice_peak_b = max_abs_output(left, right, 2048);
	if (voice_peak_b == 0)
	{
		fprintf(stderr, "configured SPSF instance lost state after interleave\n");
		SndEmu_Stop(&spsf2);
		SndEmu_Stop(&spsf1);
		return 1;
	}

	SndEmu_Stop(&spsf2);
	SndEmu_Stop(&spsf1);

	if (expect_start(FCC_SPSF, &spsf1))
		return 1;
	SndEmu_Stop(&spsf1);

	printf("psxspu_coretest ok\n");
	return 0;
}
