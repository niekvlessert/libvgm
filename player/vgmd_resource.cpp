#include "vgmd_resource.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sstream>

VGMDResourceManager::VGMDResourceManager()
{
	Reset();
}

void VGMDResourceManager::Reset(void)
{
	_resources.clear();
	_embedded.clear();
	_lastError.clear();
}

void VGMDResourceManager::SetError(const std::string& text)
{
	_lastError = text;
}

const std::string& VGMDResourceManager::GetLastError(void) const
{
	return _lastError;
}

bool VGMDResourceManager::HasManifest(void) const
{
	return ! _resources.empty();
}

UINT8 VGMDResourceManager::ParseManifest(const UINT8* data, UINT32 size)
{
	if (size < 8 || memcmp(data, "VGMDMAN", 7))
	{
		SetError("invalid VGMD manifest block");
		return 0xF0;
	}
	std::string text((const char*)data + 7, (const char*)data + size);
	std::istringstream lines(text);
	std::string line;
	bool gotHeader = false;
	while(std::getline(lines, line))
	{
		if (! line.empty() && line[line.size() - 1] == '\r')
			line.erase(line.size() - 1);
		if (line.empty() || line[0] == '#')
			continue;
		std::istringstream ls(line);
		std::string kind;
		ls >> kind;
		if (kind == "vgmd")
		{
			std::string ver;
			ls >> ver;
			gotHeader = (ver == "1");
			if (! gotHeader)
			{
				SetError("unsupported VGMD manifest version");
				return 0xF1;
			}
			continue;
		}
		if (kind == "resource")
		{
			VGMDExternalResource res;
			unsigned int blockType = 0;
			unsigned int chipID = 0;
			unsigned int dataOffset = 0;
			ls >> res.id >> std::hex >> res.blockOffset >> blockType >> chipID
				>> std::dec >> res.dataSize >> res.path;
			if (! gotHeader || res.id.empty() || res.path.empty() || ls.fail())
			{
				SetError("malformed VGMD resource entry");
				return 0xF2;
			}
			if (! IsSafeRelativePath(res.path))
			{
				SetError("unsafe VGMD resource path: " + res.path);
				return 0xF3;
			}
			res.blockType = (UINT8)blockType;
			res.chipID = (UINT8)chipID;
			res.dataOffset = 0;
			if (ls >> dataOffset)
				res.dataOffset = dataOffset;
			res.required = true;
			_resources.push_back(res);
			continue;
		}
		SetError("unknown VGMD manifest line: " + line);
		return 0xF4;
	}
	if (! gotHeader)
	{
		SetError("missing VGMD manifest header");
		return 0xF5;
	}
	return 0x00;
}

UINT8 VGMDResourceManager::AddEmbedded(const std::string& id, const UINT8* data, UINT32 size)
{
	if (size == 0)
		_embedded[id] = std::vector<UINT8>();
	else
		_embedded[id] = std::vector<UINT8>(data, data + size);
	return 0x00;
}

UINT8 VGMDResourceManager::LoadRequired(const std::string& baseFile)
{
	std::string baseDir = DirName(baseFile);
	std::map<std::string, std::vector<UINT8> > fileCache;
	for (size_t i = 0; i < _resources.size(); i++)
	{
		VGMDExternalResource& res = _resources[i];
		std::map<std::string, std::vector<UINT8> >::const_iterator emb = _embedded.find(res.id);
		if (emb != _embedded.end())
		{
			res.data = emb->second;
		}
		else
		{
			if (baseFile.empty())
			{
				if (res.required)
				{
					SetError("required VGMD resource has no local base path: " + res.path);
					return 0xE0;
				}
				continue;
			}
			std::string fullPath = JoinPath(baseDir, res.path);
			std::map<std::string, std::vector<UINT8> >::iterator fileIt = fileCache.find(fullPath);
			if (fileIt == fileCache.end())
			{
				std::vector<UINT8> fileData;
				if (! ReadFile(fullPath, fileData))
				{
					if (res.required)
					{
						SetError("missing required VGMD resource: " + res.path);
						return 0xE0;
					}
					continue;
				}
				fileIt = fileCache.insert(std::make_pair(fullPath, fileData)).first;
			}
			const std::vector<UINT8>& fileData = fileIt->second;
			if (res.dataOffset > fileData.size() || res.dataSize > fileData.size() - res.dataOffset)
			{
				SetError("VGMD resource range out of bounds: " + res.path);
				return 0xE1;
			}
			res.data.assign(fileData.begin() + res.dataOffset, fileData.begin() + res.dataOffset + res.dataSize);
		}
		if (res.data.size() != res.dataSize)
		{
			SetError("VGMD resource size mismatch: " + res.path);
			return 0xE1;
		}
	}
	return 0x00;
}

const VGMDExternalResource* VGMDResourceManager::GetByID(const std::string& id) const
{
	for (size_t i = 0; i < _resources.size(); i++)
	{
		if (_resources[i].id == id)
			return &_resources[i];
	}
	return NULL;
}

const VGMDExternalResource* VGMDResourceManager::GetByBlockOffset(UINT32 blockOffset) const
{
	for (size_t i = 0; i < _resources.size(); i++)
	{
		if (_resources[i].blockOffset == blockOffset)
			return &_resources[i];
	}
	return NULL;
}

bool VGMDResourceManager::IsSafeRelativePath(const std::string& path)
{
	if (path.empty())
		return false;
	if (path[0] == '/' || path[0] == '\\')
		return false;
	if (path.find(':') != std::string::npos)
		return false;
	if (path.find("://") != std::string::npos)
		return false;
	std::istringstream parts(path);
	std::string part;
	unsigned int partIdx = 0;
	while(std::getline(parts, part, '/'))
	{
		if (part.empty() || part == ".")
			return false;
		if (part == "..")
		{
			if (partIdx != 0)
				return false;
			std::string rest;
			if (! std::getline(parts, rest, '/'))
				return false;
			if (rest != "resources")
				return false;
			partIdx += 2;
			continue;
		}
		if (part.find('\\') != std::string::npos)
			return false;
		partIdx++;
	}
	return true;
}

std::string VGMDResourceManager::DirName(const std::string& path)
{
	size_t pos = path.find_last_of("/\\");
	if (pos == std::string::npos)
		return std::string(".");
	if (pos == 0)
		return path.substr(0, 1);
	return path.substr(0, pos);
}

std::string VGMDResourceManager::JoinPath(const std::string& baseDir, const std::string& relPath)
{
	if (baseDir.empty() || baseDir == ".")
		return relPath;
	char last = baseDir[baseDir.size() - 1];
	if (last == '/' || last == '\\')
		return baseDir + relPath;
	return baseDir + "/" + relPath;
}

bool VGMDResourceManager::ReadFile(const std::string& path, std::vector<UINT8>& data)
{
	FILE* hFile = fopen(path.c_str(), "rb");
	if (hFile == NULL)
		return false;
	fseek(hFile, 0, SEEK_END);
	long len = ftell(hFile);
	if (len < 0)
	{
		fclose(hFile);
		return false;
	}
	rewind(hFile);
	data.resize((size_t)len);
	if (len && fread(&data[0], 1, (size_t)len, hFile) != (size_t)len)
	{
		fclose(hFile);
		data.clear();
		return false;
	}
	fclose(hFile);
	return true;
}
