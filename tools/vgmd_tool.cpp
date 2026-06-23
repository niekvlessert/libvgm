#include "../player/vgmd_resource.hpp"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sstream>
#include <string>
#include <vector>

static UINT16 rd16(const UINT8* p) { return (UINT16)(p[0] | (p[1] << 8)); }
static UINT32 rd32(const UINT8* p) { return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24); }
static void wr16(std::vector<UINT8>& v, UINT16 x) { v.push_back((UINT8)x); v.push_back((UINT8)(x >> 8)); }
static void wr32(std::vector<UINT8>& v, UINT32 x) { v.push_back((UINT8)x); v.push_back((UINT8)(x >> 8)); v.push_back((UINT8)(x >> 16)); v.push_back((UINT8)(x >> 24)); }
static void put32(std::vector<UINT8>& v, UINT32 pos, UINT32 x) { v[pos+0]=(UINT8)x; v[pos+1]=(UINT8)(x>>8); v[pos+2]=(UINT8)(x>>16); v[pos+3]=(UINT8)(x>>24); }

struct Block
{
	UINT32 oldPos;
	UINT32 oldLen;
	UINT32 newPos;
	UINT8 type;
	UINT8 chipID;
	std::string id;
	std::string path;
	std::vector<UINT8> payload;
};

static bool readFile(const char* path, std::vector<UINT8>& data)
{
	FILE* f = fopen(path, "rb");
	if (! f) return false;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	if (len < 0) { fclose(f); return false; }
	rewind(f);
	data.resize((size_t)len);
	if (len && fread(&data[0], 1, (size_t)len, f) != (size_t)len) { fclose(f); return false; }
	fclose(f);
	return true;
}

static bool writeFile(const std::string& path, const std::vector<UINT8>& data)
{
	FILE* f = fopen(path.c_str(), "wb");
	if (! f) return false;
	if (! data.empty() && fwrite(&data[0], 1, data.size(), f) != data.size()) { fclose(f); return false; }
	fclose(f);
	return true;
}

static UINT32 relOfs(const std::vector<UINT8>& v, UINT32 pos)
{
	UINT32 ofs = rd32(&v[pos]);
	return ofs ? pos + ofs : 0;
}

static UINT32 dataOffset(const std::vector<UINT8>& v)
{
	UINT32 ver = rd32(&v[0x08]);
	UINT32 ofs = (ver >= 0x150 && v.size() >= 0x38) ? relOfs(v, 0x34) : 0;
	return ofs ? ofs : 0x40;
}

static UINT32 cmdLen(UINT8 cmd)
{
	if (cmd == 0x66 || cmd == 0x67) return 0;
	if (cmd == 0x61) return 3;
	if (cmd == 0x62 || cmd == 0x63 || (cmd >= 0x70 && cmd <= 0x8F)) return 1;
	if (cmd == 0x90 || cmd == 0x91 || cmd == 0x95) return 5;
	if (cmd == 0x92) return 6;
	if (cmd == 0x93) return 11;
	if (cmd == 0x94) return 2;
	if (cmd == 0x68) return 12;
	if (cmd == 0xE0 || cmd == 0xE1) return 5;
	if (cmd >= 0x30 && cmd <= 0x3F) return 2;
	if (cmd >= 0x40 && cmd <= 0x4F) return 3;
	if (cmd >= 0x50 && cmd <= 0x5F) return 3;
	if (cmd >= 0xA0 && cmd <= 0xBF) return 3;
	if (cmd >= 0xC0 && cmd <= 0xCF) return 4;
	if (cmd >= 0xD0 && cmd <= 0xDF) return 4;
	if (cmd >= 0xF0 && cmd <= 0xFF) return (cmd == 0xF1) ? 13 : 5;
	return 1;
}

static bool detachType(UINT8 type)
{
	return type == 0x06 || type == 0x84 || type == 0x87 || type == 0xE0;
}

static void appendBlock(std::vector<UINT8>& out, UINT8 type, UINT8 chipID, const std::vector<UINT8>& payload)
{
	out.push_back(0x67);
	out.push_back(0x66);
	out.push_back(type);
	wr32(out, (chipID ? 0x80000000U : 0) | (UINT32)payload.size());
	out.insert(out.end(), payload.begin(), payload.end());
}

static std::vector<UINT8> refPayload(const std::string& id)
{
	std::vector<UINT8> p;
	const char* magic = "VGMDREF";
	p.insert(p.end(), magic, magic + 7);
	p.insert(p.end(), id.begin(), id.end());
	p.push_back('\0');
	return p;
}

static UINT32 mapped(UINT32 oldOfs, UINT32 oldDataOfs, UINT32 manifestLen, const std::vector<Block>& blocks)
{
	INT32 delta = (INT32)manifestLen;
	for (size_t i = 0; i < blocks.size(); i++)
	{
		if (blocks[i].oldPos >= oldOfs)
			break;
		delta += (INT32)(7 + refPayload(blocks[i].id).size()) - (INT32)blocks[i].oldLen;
	}
	return oldOfs + delta;
}

static std::string baseName(const char* path)
{
	std::string s(path);
	size_t p = s.find_last_of("/\\");
	return p == std::string::npos ? s : s.substr(p + 1);
}

static bool hasSuffix(const std::string& s, const char* suffix)
{
	std::string x(suffix);
	return s.size() >= x.size() && s.substr(s.size() - x.size()) == x;
}

static std::vector<UINT8> makeContainer(const std::vector<UINT8>& vgmd, const std::vector<Block>& blocks)
{
	std::vector<UINT8> out;
	const char* magic = "VGMDZ001";
	out.insert(out.end(), magic, magic + 8);
	wr32(out, (UINT32)vgmd.size());
	wr32(out, (UINT32)blocks.size());
	out.insert(out.end(), vgmd.begin(), vgmd.end());
	for (size_t i = 0; i < blocks.size(); i++)
	{
		wr16(out, (UINT16)blocks[i].id.size());
		wr32(out, (UINT32)blocks[i].payload.size());
		out.insert(out.end(), blocks[i].id.begin(), blocks[i].id.end());
		out.insert(out.end(), blocks[i].payload.begin(), blocks[i].payload.end());
	}
	return out;
}

static bool unpackContainer(const std::vector<UINT8>& container, std::vector<UINT8>& vgmd, VGMDResourceManager& rm)
{
	if (container.size() < 0x10 || memcmp(&container[0], "VGMDZ001", 8))
		return false;
	UINT32 vgmSize = rd32(&container[0x08]);
	UINT32 resCount = rd32(&container[0x0C]);
	UINT32 pos = 0x10;
	if (vgmSize > container.size() - pos)
		return false;
	vgmd.assign(container.begin() + pos, container.begin() + pos + vgmSize);
	pos += vgmSize;
	for (UINT32 i = 0; i < resCount; i++)
	{
		if (pos + 6 > container.size())
			return false;
		UINT16 idLen = rd16(&container[pos + 0]);
		UINT32 dataLen = rd32(&container[pos + 2]);
		pos += 6;
		if (idLen == 0 || idLen > container.size() - pos)
			return false;
		std::string id((const char*)&container[pos], (const char*)&container[pos + idLen]);
		pos += idLen;
		if (dataLen > container.size() - pos)
			return false;
		rm.AddEmbedded(id, dataLen ? &container[pos] : NULL, dataLen);
		pos += dataLen;
	}
	return true;
}

static int extractMain(int argc, char** argv)
{
	if (argc < 4)
	{
		fprintf(stderr, "usage: vgmd_extract in.vgm out.vgmd resource-dir\n");
		return 2;
	}
	std::vector<UINT8> in;
	if (! readFile(argv[1], in) || in.size() < 0x40 || memcmp(&in[0], "Vgm ", 4))
	{
		fprintf(stderr, "vgmd_extract: failed to read VGM input\n");
		return 1;
	}
	UINT32 dOfs = dataOffset(in);
	UINT32 gd3 = relOfs(in, 0x14);
	UINT32 eof = relOfs(in, 0x04);
	UINT32 dEnd = (gd3 && gd3 > dOfs) ? gd3 : eof;
	std::vector<Block> blocks;
	for (UINT32 pos = dOfs; pos < dEnd; )
	{
		UINT8 c = in[pos];
		if (c == 0x66) break;
		if (c == 0x67)
		{
			if (pos + 7 > dEnd) break;
			UINT8 t = in[pos + 2];
			UINT32 rawLen = rd32(&in[pos + 3]);
			UINT32 len = rawLen & 0x7FFFFFFF;
			if (len > dEnd - pos - 7) break;
			if (detachType(t))
			{
				Block b;
				char name[64];
				b.oldPos = pos;
				b.oldLen = 7 + len;
				b.type = t;
				b.chipID = (UINT8)(rawLen >> 31);
				snprintf(name, sizeof(name), "blk_%06x_%02x_%u.bin", pos, t, b.chipID);
				b.id = name;
				b.path = std::string(argv[3]) + "/" + name;
				b.payload.assign(&in[pos + 7], &in[pos + 7 + len]);
				blocks.push_back(b);
			}
			pos += 7 + len;
		}
		else
		{
			UINT32 len = cmdLen(c);
			if (! len || len > dEnd - pos) break;
			pos += len;
		}
	}
	std::ostringstream mf;
	mf << "VGMDMAN" << "vgmd 1\n";
	for (size_t i = 0; i < blocks.size(); i++)
	{
		std::string rel = std::string(argv[3]) + "/" + baseName(blocks[i].path.c_str());
		mf << "resource " << blocks[i].id << " " << std::hex << blocks[i].oldPos << " "
			<< (unsigned int)blocks[i].type << " " << (unsigned int)blocks[i].chipID << std::dec << " "
			<< blocks[i].payload.size() << " " << rel << "\n";
	}
	std::string mfText = mf.str();
	std::vector<UINT8> mfPayload(mfText.begin(), mfText.end());
	std::vector<UINT8> mfBlock;
	appendBlock(mfBlock, VGMD_MANIFEST_BLOCK, 0, mfPayload);
	std::vector<UINT8> out(in.begin(), in.begin() + dOfs);
	out.insert(out.end(), mfBlock.begin(), mfBlock.end());
	for (UINT32 pos = dOfs; pos < dEnd; )
	{
		if (in[pos] == 0x66)
		{
			out.push_back(0x66);
			pos++;
			break;
		}
		bool replaced = false;
		for (size_t i = 0; i < blocks.size(); i++)
		{
			if (blocks[i].oldPos == pos)
			{
				blocks[i].newPos = (UINT32)out.size();
				std::vector<UINT8> rp = refPayload(blocks[i].id);
				appendBlock(out, VGMD_REFERENCE_BLOCK, 0, rp);
				pos += blocks[i].oldLen;
				replaced = true;
				break;
			}
		}
		if (! replaced)
		{
			UINT32 next = pos + ((in[pos] == 0x67) ? 7 + (rd32(&in[pos + 3]) & 0x7FFFFFFF) : cmdLen(in[pos]));
			out.insert(out.end(), &in[pos], &in[next]);
			pos = next;
		}
	}
	UINT32 newDataEnd = (UINT32)out.size();
	if (dEnd < in.size())
		out.insert(out.end(), in.begin() + dEnd, in.end());
	if (gd3) put32(out, 0x14, newDataEnd - 0x14);
	put32(out, 0x04, (UINT32)out.size() - 0x04);
	UINT32 loop = relOfs(in, 0x1C);
	if (loop) put32(out, 0x1C, mapped(loop, dOfs, (UINT32)mfBlock.size(), blocks) - 0x1C);
	if (hasSuffix(argv[2], ".vgmdz"))
	{
		std::vector<UINT8> container = makeContainer(out, blocks);
		if (! writeFile(argv[2], container))
		{
			fprintf(stderr, "vgmd_extract: failed to write %s\n", argv[2]);
			return 1;
		}
		printf("detached %u embedded resource(s) into container\n", (unsigned int)blocks.size());
		return 0;
	}
	if (! writeFile(argv[2], out))
	{
		fprintf(stderr, "vgmd_extract: failed to write %s\n", argv[2]);
		return 1;
	}
	for (size_t i = 0; i < blocks.size(); i++)
	{
		if (! writeFile(blocks[i].path, blocks[i].payload))
		{
			fprintf(stderr, "vgmd_extract: failed to write %s\n", blocks[i].path.c_str());
			return 1;
		}
	}
	printf("detached %u resource(s)\n", (unsigned int)blocks.size());
	return 0;
}

static int embedMain(int argc, char** argv)
{
	if (argc < 3)
	{
		fprintf(stderr, "usage: vgmd_embed in.vgmd out.vgm\n");
		return 2;
	}
	std::vector<UINT8> in;
	VGMDResourceManager rm;
	if (! readFile(argv[1], in))
	{
		fprintf(stderr, "vgmd_embed: failed to read VGMD input\n");
		return 1;
	}
	if (in.size() >= 0x10 && ! memcmp(&in[0], "VGMDZ001", 8))
	{
		std::vector<UINT8> unpacked;
		if (! unpackContainer(in, unpacked, rm))
		{
			fprintf(stderr, "vgmd_embed: invalid VGMDZ container\n");
			return 1;
		}
		in.swap(unpacked);
	}
	if (in.size() < 0x40 || memcmp(&in[0], "Vgm ", 4))
	{
		fprintf(stderr, "vgmd_embed: failed to read VGMD input\n");
		return 1;
	}
	UINT32 dOfs = dataOffset(in);
	UINT32 gd3 = relOfs(in, 0x14);
	UINT32 eof = relOfs(in, 0x04);
	UINT32 dEnd = (gd3 && gd3 > dOfs) ? gd3 : eof;
	for (UINT32 pos = dOfs; pos < dEnd; )
	{
		if (in[pos] == 0x67)
		{
			UINT32 len = rd32(&in[pos + 3]) & 0x7FFFFFFF;
			if (in[pos + 2] == VGMD_MANIFEST_BLOCK)
				rm.ParseManifest(&in[pos + 7], len);
			pos += 7 + len;
		}
		else if (in[pos] == 0x66) break;
		else pos += cmdLen(in[pos]);
	}
	if (rm.LoadRequired(argv[1]))
	{
		fprintf(stderr, "vgmd_embed: %s\n", rm.GetLastError().c_str());
		return 1;
	}
	std::vector<UINT8> out(in.begin(), in.begin() + dOfs);
	for (UINT32 pos = dOfs; pos < dEnd; )
	{
		if (in[pos] == 0x67)
		{
			UINT8 t = in[pos + 2];
			UINT32 len = rd32(&in[pos + 3]) & 0x7FFFFFFF;
			if (t == VGMD_MANIFEST_BLOCK)
			{
				pos += 7 + len;
				continue;
			}
			if (t == VGMD_REFERENCE_BLOCK && len >= 8 && ! memcmp(&in[pos + 7], "VGMDREF", 7))
			{
				std::string id((const char*)&in[pos + 14], (const char*)&in[pos + 7 + len]);
				while(! id.empty() && id[id.size() - 1] == '\0') id.erase(id.size() - 1);
				const VGMDExternalResource* res = rm.GetByID(id);
				if (! res)
				{
					fprintf(stderr, "vgmd_embed: missing manifest resource %s\n", id.c_str());
					return 1;
				}
				appendBlock(out, res->blockType, res->chipID, res->data);
				pos += 7 + len;
				continue;
			}
			out.insert(out.end(), &in[pos], &in[pos + 7 + len]);
			pos += 7 + len;
		}
		else
		{
			UINT32 len = (in[pos] == 0x66) ? 1 : cmdLen(in[pos]);
			out.insert(out.end(), &in[pos], &in[pos + len]);
			pos += len;
			if (in[pos - len] == 0x66) break;
		}
	}
	UINT32 newDataEnd = (UINT32)out.size();
	if (dEnd < in.size()) out.insert(out.end(), in.begin() + dEnd, in.end());
	if (gd3) put32(out, 0x14, newDataEnd - 0x14);
	put32(out, 0x04, (UINT32)out.size() - 0x04);
	if (! writeFile(argv[2], out))
	{
		fprintf(stderr, "vgmd_embed: failed to write %s\n", argv[2]);
		return 1;
	}
	return 0;
}

int main(int argc, char** argv)
{
	std::string exe = baseName(argv[0]);
	if (exe.find("embed") != std::string::npos)
		return embedMain(argc, argv);
	return extractMain(argc, argv);
}
