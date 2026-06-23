#include "../player/vgmd_resource.hpp"

#include <stdio.h>
#include <string>
#include <vector>

static int expect(bool ok, const char* msg)
{
	if (! ok)
	{
		fprintf(stderr, "FAIL: %s\n", msg);
		return 1;
	}
	return 0;
}

static std::vector<UINT8> manifest(const std::string& text)
{
	std::vector<UINT8> data;
	const char* magic = "VGMDMAN";
	data.insert(data.end(), magic, magic + 7);
	data.insert(data.end(), text.begin(), text.end());
	return data;
}

int main(void)
{
	int fails = 0;
	UINT8 ymf278bData[] = {0x00,0x20,0x00,0x00,0x04,0x00,0x00,0x00,0xde,0xad,0xbe,0xef};
	UINT8 scspData[] = {0x00,0x10,0x00,0x00,0xca,0xfe,0xba,0xbe};
	std::string text = "vgmd 1\n";
	text += "resource ymf278b-rom 40 84 0 12 res/ymf278b.bin\n";
	text += "resource scsp-ram 60 e0 0 8 res/scsp.bin\n";
	std::vector<UINT8> mf = manifest(text);
	VGMDResourceManager rm;
	fails += expect(rm.ParseManifest(&mf[0], (UINT32)mf.size()) == 0, "parse YMF278B/SCSP manifest");
	rm.AddEmbedded("ymf278b-rom", ymf278bData, sizeof(ymf278bData));
	rm.AddEmbedded("scsp-ram", scspData, sizeof(scspData));
	fails += expect(rm.LoadRequired("song.vgmd") == 0, "load embedded resources");
	const VGMDExternalResource* ym = rm.GetByID("ymf278b-rom");
	const VGMDExternalResource* scsp = rm.GetByID("scsp-ram");
	fails += expect(ym != NULL && ym->blockType == 0x84 && ym->data.size() == sizeof(ymf278bData), "YMF278B resource metadata");
	fails += expect(scsp != NULL && scsp->blockType == 0xE0 && scsp->data.size() == sizeof(scspData), "SCSP resource metadata");
	fails += expect(! VGMDResourceManager::IsSafeRelativePath("../bad.bin"), "reject path traversal");
	fails += expect(! VGMDResourceManager::IsSafeRelativePath("/tmp/bad.bin"), "reject absolute path");
	fails += expect(! VGMDResourceManager::IsSafeRelativePath("http://bad"), "reject network path");
	
	VGMDResourceManager bad;
	std::string badText = "vgmd 1\nresource ymf278b-rom 40 84 0 13 res/ymf278b.bin\n";
	std::vector<UINT8> badMf = manifest(badText);
	bad.ParseManifest(&badMf[0], (UINT32)badMf.size());
	bad.AddEmbedded("ymf278b-rom", ymf278bData, sizeof(ymf278bData));
	fails += expect(bad.LoadRequired("song.vgmd") != 0, "reject size mismatch");
	return fails ? 1 : 0;
}
