#include "../player/vgmd_resource.hpp"

#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

static UINT32 rd32(const UINT8* p) { return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24); }
static void wr32(std::vector<UINT8>& v, UINT32 x) { v.push_back((UINT8)x); v.push_back((UINT8)(x >> 8)); v.push_back((UINT8)(x >> 16)); v.push_back((UINT8)(x >> 24)); }
static void put32(std::vector<UINT8>& v, UINT32 pos, UINT32 x) { v[pos+0]=(UINT8)x; v[pos+1]=(UINT8)(x>>8); v[pos+2]=(UINT8)(x>>16); v[pos+3]=(UINT8)(x>>24); }

struct PackBlock
{
	UINT32 oldPos;
	UINT32 oldLen;
	UINT8 type;
	UINT8 chipID;
	std::string id;
	std::string dedupeKey;
	std::string resourcePath;
	UINT32 resourceOffset;
	UINT32 dataSize;
	std::vector<UINT8> payload;
};

struct BankRewrite
{
	UINT32 oldOffset;
	UINT32 size;
	UINT32 newOffset;
};

static bool packBlockOrder(const PackBlock& a, const PackBlock& b)
{
	if (! a.oldLen && b.oldLen) return true;
	if (a.oldLen && ! b.oldLen) return false;
	return a.oldPos < b.oldPos;
}

static std::string payloadKey(const UINT8* data, UINT32 size)
{
	return size ? std::string((const char*)data, (const char*)data + size) : std::string();
}

static std::string payloadKey(const std::vector<UINT8>& data)
{
	return data.empty() ? std::string() : payloadKey(&data[0], (UINT32)data.size());
}

struct PackTrack
{
	std::string inputName;
	std::string trackPath;
	std::vector<PackBlock> blocks;
};

struct PackResource
{
	std::string dedupeKey;
	std::string path;
	UINT32 size;
	UINT32 offset;
};

static bool hasSuffixCI(const std::string& s, const char* suffix)
{
	std::string a = s;
	std::string b = suffix;
	std::transform(a.begin(), a.end(), a.begin(), ::tolower);
	std::transform(b.begin(), b.end(), b.begin(), ::tolower);
	return a.size() >= b.size() && a.substr(a.size() - b.size()) == b;
}

static std::string joinPath(const std::string& a, const std::string& b)
{
	if (a.empty())
		return b;
	char last = a[a.size() - 1];
	if (last == '/' || last == '\\')
		return a + b;
	return a + "/" + b;
}

static std::string baseName(const std::string& path)
{
	size_t pos = path.find_last_of("/\\");
	return pos == std::string::npos ? path : path.substr(pos + 1);
}

static std::string stripExt(const std::string& name)
{
	size_t pos = name.find_last_of('.');
	return pos == std::string::npos ? name : name.substr(0, pos);
}

static std::string safeStem(const std::string& name)
{
	std::string out = stripExt(baseName(name));
	for (size_t i = 0; i < out.size(); i++)
	{
		char c = out[i];
		if (! ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
			out[i] = '_';
	}
	if (out.empty())
		out = "track";
	return out;
}

static bool makeDir(const std::string& path)
{
	if (mkdir(path.c_str(), 0777) == 0)
		return true;
	if (errno == EEXIST)
	{
		struct stat st;
		return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
	}
	return false;
}

static bool readFile(const std::string& path, std::vector<UINT8>& data)
{
	FILE* f = fopen(path.c_str(), "rb");
	if (! f)
		return false;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	if (len < 0)
	{
		fclose(f);
		return false;
	}
	rewind(f);
	data.resize((size_t)len);
	if (len && fread(&data[0], 1, (size_t)len, f) != (size_t)len)
	{
		fclose(f);
		return false;
	}
	fclose(f);
	return true;
}

static bool readGZFile(const std::string& path, std::vector<UINT8>& data)
{
	gzFile gz = gzopen(path.c_str(), "rb");
	if (gz == NULL)
		return false;
	data.clear();
	UINT8 buf[0x4000];
	while(true)
	{
		int rd = gzread(gz, buf, sizeof(buf));
		if (rd < 0)
		{
			gzclose(gz);
			return false;
		}
		if (rd == 0)
			break;
		data.insert(data.end(), buf, buf + rd);
	}
	gzclose(gz);
	return true;
}

static bool writeFile(const std::string& path, const std::vector<UINT8>& data)
{
	FILE* f = fopen(path.c_str(), "wb");
	if (! f)
		return false;
	if (! data.empty() && fwrite(&data[0], 1, data.size(), f) != data.size())
	{
		fclose(f);
		return false;
	}
	fclose(f);
	return true;
}

static UINT32 relOfs(const std::vector<UINT8>& v, UINT32 pos)
{
	if (pos + 4 > v.size())
		return 0;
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

static void appendDataBlock(std::vector<UINT8>& out, UINT8 type, UINT8 chipID, const std::vector<UINT8>& payload)
{
	out.push_back(0x67);
	out.push_back(0x66);
	out.push_back(type);
	wr32(out, (chipID ? 0x80000000U : 0) | (UINT32)payload.size());
	out.insert(out.end(), payload.begin(), payload.end());
}

static std::vector<UINT8> refPayload(const std::string& id)
{
	std::vector<UINT8> out;
	const char* magic = "VGMDREF";
	out.insert(out.end(), magic, magic + 7);
	out.insert(out.end(), id.begin(), id.end());
	out.push_back('\0');
	return out;
}

static UINT32 mappedOffset(UINT32 oldOfs, UINT32 manifestBlockLen, UINT32 initialInsertLen, const std::vector<PackBlock>& blocks)
{
	INT32 delta = (INT32)manifestBlockLen + (INT32)initialInsertLen;
	for (size_t i = 0; i < blocks.size(); i++)
	{
		if (! blocks[i].oldLen)
			continue;
		if (blocks[i].oldPos >= oldOfs)
			break;
		if (blocks[i].id.empty())
			delta -= (INT32)blocks[i].oldLen;
		else
			delta += (INT32)(7 + refPayload(blocks[i].id).size()) - (INT32)blocks[i].oldLen;
	}
	return oldOfs + delta;
}

static UINT32 findBankRewrite(UINT32 oldOffset, UINT32 size, const std::vector<BankRewrite>& rewrites)
{
	for (size_t i = 0; i < rewrites.size(); i++)
	{
		if (rewrites[i].oldOffset == oldOffset && rewrites[i].size == size)
			return rewrites[i].newOffset;
	}
	return oldOffset;
}

static std::string jsonEscape(const std::string& s)
{
	std::string out;
	for (size_t i = 0; i < s.size(); i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\')
		{
			out.push_back('\\');
			out.push_back((char)c);
		}
		else if (c == '\n')
			out += "\\n";
		else if (c == '\r')
			out += "\\r";
		else if (c == '\t')
			out += "\\t";
		else if (c < 0x20)
		{
			char tmp[8];
			snprintf(tmp, sizeof(tmp), "\\u%04x", c);
			out += tmp;
		}
		else
			out.push_back((char)c);
	}
	return out;
}

static bool listInputTracks(const std::string& inputDir, std::vector<std::string>& tracks)
{
	DIR* dir = opendir(inputDir.c_str());
	if (dir == NULL)
		return false;
	tracks.clear();
	while(true)
	{
		struct dirent* ent = readdir(dir);
		if (ent == NULL)
			break;
		std::string name = ent->d_name;
		if (name == "." || name == "..")
			continue;
		if (hasSuffixCI(name, ".vgm") || hasSuffixCI(name, ".vgz"))
			tracks.push_back(name);
	}
	closedir(dir);
	std::sort(tracks.begin(), tracks.end());
	return true;
}

static bool loadVGM(const std::string& path, std::vector<UINT8>& data)
{
	if (hasSuffixCI(path, ".vgz"))
		return readGZFile(path, data);
	return readFile(path, data);
}

static bool createTrackVGMD(const std::vector<UINT8>& in, UINT32 threshold, std::vector<UINT8>& out,
							std::vector<PackBlock>& blocks, std::map<std::string, PackResource>& resources,
							std::vector<UINT8>& packBlob)
{
	if (in.size() < 0x40 || memcmp(&in[0], "Vgm ", 4))
		return false;
	UINT32 dOfs = dataOffset(in);
	UINT32 eof = relOfs(in, 0x04);
	UINT32 gd3 = relOfs(in, 0x14);
	UINT32 dEnd = (gd3 && gd3 > dOfs && gd3 < eof) ? gd3 : eof;
	if (dOfs >= in.size() || dEnd > in.size() || dEnd < dOfs)
		return false;
	blocks.clear();
	std::vector<UINT8> c1Bank;
	std::vector<PackBlock> c1OrigBlocks;
	std::vector<BankRewrite> bankRewrites;
	UINT32 c1NeededSize = 0;
	for (UINT32 pos = dOfs; pos < dEnd; )
	{
		UINT8 cmd = in[pos];
		if (cmd == 0x66)
			break;
		if (cmd == 0x67)
		{
			if (pos + 7 > dEnd)
				return false;
			UINT8 type = in[pos + 2];
			UINT32 rawLen = rd32(&in[pos + 3]);
			UINT32 len = rawLen & 0x7FFFFFFF;
			if (len > dEnd - pos - 7)
				return false;
			if (type == 0xC1)
			{
				PackBlock b;
				b.oldPos = pos;
				b.oldLen = 7 + len;
				b.type = type;
				b.chipID = (UINT8)(rawLen >> 31);
				b.resourceOffset = 0;
				b.dataSize = len;
				b.payload.assign(&in[pos + 7], &in[pos + 7 + len]);
				c1OrigBlocks.push_back(b);
				c1Bank.insert(c1Bank.end(), b.payload.begin(), b.payload.end());
			}
			else if (type != VGMD_MANIFEST_BLOCK && type != VGMD_REFERENCE_BLOCK && len >= threshold)
			{
				PackBlock b;
				char idBuf[96];
				b.oldPos = pos;
				b.oldLen = 7 + len;
				b.type = type;
				b.chipID = (UINT8)(rawLen >> 31);
				b.payload.assign(&in[pos + 7], &in[pos + 7 + len]);
				b.dedupeKey = payloadKey(b.payload);
				snprintf(idBuf, sizeof(idBuf), "blk_%06x_%02x_%u", pos, type, b.chipID);
				b.id = idBuf;
				b.resourcePath = "pack.bin";
				b.dataSize = (UINT32)b.payload.size();
				if (resources.find(b.dedupeKey) == resources.end())
				{
					PackResource res;
					res.dedupeKey = b.dedupeKey;
					res.path = "pack.bin";
					res.size = (UINT32)b.payload.size();
					res.offset = (UINT32)packBlob.size();
					packBlob.insert(packBlob.end(), b.payload.begin(), b.payload.end());
					resources[b.dedupeKey] = res;
				}
				b.resourceOffset = resources[b.dedupeKey].offset;
				blocks.push_back(b);
			}
			pos += 7 + len;
		}
		else
		{
			UINT32 len = cmdLen(cmd);
			if (! len || len > dEnd - pos)
				return false;
			if (cmd == 0xF1)
			{
				UINT32 oldBankOfs = rd32(&in[pos + 0x01]);
				UINT32 copyLen = rd32(&in[pos + 0x09]);
				if (copyLen && oldBankOfs <= c1Bank.size() && copyLen <= c1Bank.size() - oldBankOfs)
				{
					const UINT8* chunk = &c1Bank[oldBankOfs];
					std::string sha = payloadKey(chunk, copyLen);
					if (resources.find(sha) == resources.end())
					{
						PackResource res;
						res.dedupeKey = sha;
						res.path = "pack.bin";
						res.size = copyLen;
						res.offset = (UINT32)packBlob.size();
						packBlob.insert(packBlob.end(), chunk, chunk + copyLen);
						resources[sha] = res;
					}
					BankRewrite rw;
					rw.oldOffset = oldBankOfs;
					rw.size = copyLen;
					rw.newOffset = resources[sha].offset;
					bankRewrites.push_back(rw);
					if (rw.newOffset + copyLen > c1NeededSize)
						c1NeededSize = rw.newOffset + copyLen;
				}
			}
			pos += len;
		}
	}
	if (! bankRewrites.empty() && c1Bank.size() >= threshold)
	{
		PackBlock bankBlock;
		bankBlock.oldPos = 0;
		bankBlock.oldLen = 0;
		bankBlock.type = 0xC1;
		bankBlock.chipID = 0;
		bankBlock.id = "psx_spu_pack";
		bankBlock.resourcePath = "pack.bin";
		bankBlock.resourceOffset = 0;
		bankBlock.dataSize = c1NeededSize;
		bankBlock.payload.assign(packBlob.begin(), packBlob.begin() + c1NeededSize);
		bankBlock.dedupeKey = payloadKey(bankBlock.payload);
		if (resources.find(bankBlock.dedupeKey) == resources.end())
		{
			PackResource res;
			res.dedupeKey = bankBlock.dedupeKey;
			res.path = "pack.bin";
			res.size = bankBlock.dataSize;
			res.offset = 0;
			resources[bankBlock.dedupeKey] = res;
		}
		blocks.push_back(bankBlock);
		for (size_t i = 0; i < c1OrigBlocks.size(); i++)
		{
			c1OrigBlocks[i].id.clear();
			blocks.push_back(c1OrigBlocks[i]);
		}
	}
	else
	{
		for (size_t i = 0; i < c1OrigBlocks.size(); i++)
		{
			if (c1OrigBlocks[i].payload.size() >= threshold)
			{
				PackBlock b = c1OrigBlocks[i];
				char idBuf[96];
				b.dedupeKey = payloadKey(b.payload);
				snprintf(idBuf, sizeof(idBuf), "blk_%06x_%02x_%u", b.oldPos, b.type, b.chipID);
				b.id = idBuf;
				b.resourcePath = "pack.bin";
				b.dataSize = (UINT32)b.payload.size();
				if (resources.find(b.dedupeKey) == resources.end())
				{
					PackResource res;
					res.dedupeKey = b.dedupeKey;
					res.path = "pack.bin";
					res.size = b.dataSize;
					res.offset = (UINT32)packBlob.size();
					packBlob.insert(packBlob.end(), b.payload.begin(), b.payload.end());
					resources[b.dedupeKey] = res;
				}
				b.resourceOffset = resources[b.dedupeKey].offset;
				blocks.push_back(b);
			}
		}
	}
	std::sort(blocks.begin(), blocks.end(), packBlockOrder);
	std::ostringstream mf;
	mf << "VGMDMAN" << "vgmd 1\n";
	for (size_t i = 0; i < blocks.size(); i++)
	{
		if (blocks[i].id.empty())
			continue;
		mf << "resource " << blocks[i].id << " " << std::hex << blocks[i].oldPos << " "
			<< (unsigned int)blocks[i].type << " " << (unsigned int)blocks[i].chipID << std::dec << " "
			<< blocks[i].dataSize << " " << blocks[i].resourcePath
			<< " " << blocks[i].resourceOffset << "\n";
	}
	std::string mfText = mf.str();
	std::vector<UINT8> mfPayload(mfText.begin(), mfText.end());
	std::vector<UINT8> mfBlock;
	appendDataBlock(mfBlock, VGMD_MANIFEST_BLOCK, 0, mfPayload);
	out.assign(in.begin(), in.begin() + dOfs);
	out.insert(out.end(), mfBlock.begin(), mfBlock.end());
	UINT32 initialInsertLen = 0;
	for (size_t i = 0; i < blocks.size(); i++)
	{
		if (! blocks[i].oldLen && ! blocks[i].id.empty())
		{
			std::vector<UINT8> ref = refPayload(blocks[i].id);
			appendDataBlock(out, VGMD_REFERENCE_BLOCK, 0, ref);
			initialInsertLen += 7 + (UINT32)ref.size();
		}
	}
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
			if (blocks[i].oldLen && blocks[i].oldPos == pos)
			{
				if (! blocks[i].id.empty())
				{
					std::vector<UINT8> ref = refPayload(blocks[i].id);
					appendDataBlock(out, VGMD_REFERENCE_BLOCK, 0, ref);
				}
				pos += blocks[i].oldLen;
				replaced = true;
				break;
			}
		}
		if (! replaced)
		{
			UINT32 len = (in[pos] == 0x67) ? 7 + (rd32(&in[pos + 3]) & 0x7FFFFFFF) : cmdLen(in[pos]);
			if (! len || len > dEnd - pos)
				return false;
			if (in[pos] == 0xF1)
			{
				std::vector<UINT8> cmd(&in[pos], &in[pos + len]);
				UINT32 oldBankOfs = rd32(&cmd[0x01]);
				UINT32 copyLen = rd32(&cmd[0x09]);
				put32(cmd, 0x01, findBankRewrite(oldBankOfs, copyLen, bankRewrites));
				out.insert(out.end(), cmd.begin(), cmd.end());
			}
			else
			{
				out.insert(out.end(), &in[pos], &in[pos + len]);
			}
			pos += len;
		}
	}
	UINT32 newDataEnd = (UINT32)out.size();
	if (dEnd < in.size())
		out.insert(out.end(), in.begin() + dEnd, in.end());
	if (gd3)
		put32(out, 0x14, newDataEnd - 0x14);
	UINT32 loop = relOfs(in, 0x1C);
	if (loop)
		put32(out, 0x1C, mappedOffset(loop, (UINT32)mfBlock.size(), initialInsertLen, blocks) - 0x1C);
	put32(out, 0x04, (UINT32)out.size() - 0x04);
	return true;
}

static void usage(void)
{
	fprintf(stderr, "usage: vgmpack-create [--threshold bytes] input-folder output.vgmpack\n");
}

int main(int argc, char** argv)
{
	UINT32 threshold = 4096;
	int arg = 1;
	if (argc >= 3 && ! strcmp(argv[arg], "--threshold"))
	{
		if (argc < 5)
		{
			usage();
			return 2;
		}
		threshold = (UINT32)strtoul(argv[arg + 1], NULL, 0);
		arg += 2;
	}
	if (argc - arg != 2)
	{
		usage();
		return 2;
	}
	std::string inputDir = argv[arg + 0];
	std::string outputDir = argv[arg + 1];
	std::vector<std::string> inputTracks;
	if (! listInputTracks(inputDir, inputTracks))
	{
		fprintf(stderr, "vgmpack-create: failed to list input folder %s\n", inputDir.c_str());
		return 1;
	}
	if (! makeDir(outputDir))
	{
		fprintf(stderr, "vgmpack-create: failed to create output package folder\n");
		return 1;
	}
	std::vector<PackTrack> packTracks;
	std::map<std::string, PackResource> resources;
	std::vector<UINT8> packBlob;
	std::set<std::string> usedTrackNames;
	for (size_t i = 0; i < inputTracks.size(); i++)
	{
		std::string inputPath = joinPath(inputDir, inputTracks[i]);
		std::vector<UINT8> vgm;
		if (! loadVGM(inputPath, vgm))
		{
			fprintf(stderr, "vgmpack-create: failed to load %s\n", inputPath.c_str());
			return 1;
		}
		PackTrack track;
		std::vector<UINT8> vgmd;
		std::string stem = safeStem(inputTracks[i]);
		std::string trackName = stem + ".vgmd";
		unsigned int dup = 2;
		while(usedTrackNames.find(trackName) != usedTrackNames.end())
		{
			char tmp[32];
			snprintf(tmp, sizeof(tmp), "_%u.vgmd", dup++);
			trackName = stem + tmp;
		}
		usedTrackNames.insert(trackName);
		if (! createTrackVGMD(vgm, threshold, vgmd, track.blocks, resources, packBlob))
		{
			fprintf(stderr, "vgmpack-create: failed to parse %s\n", inputPath.c_str());
			return 1;
		}
		track.inputName = inputTracks[i];
		track.trackPath = trackName;
		if (! writeFile(joinPath(outputDir, track.trackPath), vgmd))
		{
			fprintf(stderr, "vgmpack-create: failed to write %s\n", track.trackPath.c_str());
			return 1;
		}
		packTracks.push_back(track);
	}
	if (! packBlob.empty())
	{
		std::string resPath = joinPath(outputDir, "pack.bin");
		if (! writeFile(resPath, packBlob))
		{
			fprintf(stderr, "vgmpack-create: failed to write %s\n", resPath.c_str());
			return 1;
		}
	}
	printf("created %s with %u track(s), %u unique resource(s)\n",
		outputDir.c_str(), (unsigned int)packTracks.size(), (unsigned int)resources.size());
	return 0;
}
