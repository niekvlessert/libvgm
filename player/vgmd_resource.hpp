#ifndef __VGMD_RESOURCE_HPP__
#define __VGMD_RESOURCE_HPP__

#include "../stdtype.h"
#include <map>
#include <string>
#include <vector>

#define VGMD_MANIFEST_BLOCK	0xFD
#define VGMD_REFERENCE_BLOCK	0xFE

struct VGMDExternalResource
{
	std::string id;
	UINT32 blockOffset;
	UINT8 blockType;
	UINT8 chipID;
	UINT32 dataSize;
	UINT32 dataOffset;
	std::string path;
	bool required;
	std::vector<UINT8> data;
};

class VGMDResourceManager
{
public:
	VGMDResourceManager();
	void Reset(void);
	UINT8 ParseManifest(const UINT8* data, UINT32 size);
	UINT8 AddEmbedded(const std::string& id, const UINT8* data, UINT32 size);
	UINT8 LoadRequired(const std::string& baseFile);
	const VGMDExternalResource* GetByID(const std::string& id) const;
	const VGMDExternalResource* GetByBlockOffset(UINT32 blockOffset) const;
	const std::string& GetLastError(void) const;
	bool HasManifest(void) const;
	
	static bool IsSafeRelativePath(const std::string& path);
	static std::string DirName(const std::string& path);
	static std::string JoinPath(const std::string& baseDir, const std::string& relPath);

private:
	void SetError(const std::string& text);
	static bool ReadFile(const std::string& path, std::vector<UINT8>& data);
	
	std::vector<VGMDExternalResource> _resources;
	std::map<std::string, std::vector<UINT8> > _embedded;
	std::string _lastError;
};

#endif	// __VGMD_RESOURCE_HPP__
