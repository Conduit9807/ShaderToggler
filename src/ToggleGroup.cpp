///////////////////////////////////////////////////////////////////////
//
// Part of ShaderToggler, a shader toggler add on for Reshade 5+ which allows you
// to define groups of shaders to toggle them on/off with one key press
// 
// (c) Frans 'Otis_Inf' Bouma.
//
// All rights reserved.
// https://github.com/FransBouma/ShaderToggler
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met :
//
//  * Redistributions of source code must retain the above copyright notice, this
//	  list of conditions and the following disclaimer.
//
//  * Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and / or other materials provided with the distribution.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED.IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
// FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
// OR TORT(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
/////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "ToggleGroup.h"
#include "KeyData.h"

namespace ShaderToggler
{
	ToggleGroup::ToggleGroup(std::string name, int id): _id(id), _isActive(false), _isEditing(false), _isActiveAtStartup(false)
	{
		_name = name.size() > 0 ? name : "Default";
	}


	int ToggleGroup::getNewGroupId()
	{
		static atomic_int s_groupId = 0;

		++s_groupId;
		return s_groupId;
	}


	void ToggleGroup::setToggleKey(uint8_t newKeyValue, bool shiftRequired, bool altRequired, bool ctrlRequired)
	{
		_keyData.setKey(newKeyValue, shiftRequired, altRequired, ctrlRequired);
	}


	void ToggleGroup::setToggleKey(KeyData newData)
	{
		if(newData.isValid())
		{
			_keyData = newData;
		}
	}


	void ToggleGroup::storeCollectedHashes(const std::unordered_set<uint32_t> pixelShaderHashes,
	                                      const std::unordered_set<uint32_t> vertexShaderHashes,
	                                      const std::unordered_set<uint32_t> computeShaderHashes,
	                                      const std::map<uint32_t, std::vector<IndexBufferFilter>>& vertexShaderIndexBufferFilters)
	{
		clearHashes();

		for(const auto hash : vertexShaderHashes)
		{
			_vertexShaderHashes.emplace(hash);
		}
		for(const auto hash : pixelShaderHashes)
		{
			_pixelShaderHashes.emplace(hash);
		}
		for(const auto hash : computeShaderHashes)
		{
			_computeShaderHashes.emplace(hash);
		}
		for(const auto& [hash, filters] : vertexShaderIndexBufferFilters)
		{
			_vertexShaderHashes.emplace(hash);
			_vertexShaderIndexBufferFilters[hash] = filters;
		}
	}


	bool ToggleGroup::isBlockedPixelShader(uint32_t shaderHash)
	{
		return _isActive && (_pixelShaderHashes.count(shaderHash)==1);
	}


	bool ToggleGroup::isBlockedVertexShader(uint32_t shaderHash, bool isIndexed, uint64_t indexBufferHandle, uint64_t indexBufferSize, uint64_t indexBufferOffset, uint32_t indexSize, uint32_t indexCount, uint32_t firstIndex, int32_t vertexOffset,
	                                       uint64_t vertexBufferHandle, uint64_t vertexBufferSize, uint64_t vertexBufferOffset, uint32_t vertexBufferStride)
	{
		if (!_isActive || _vertexShaderHashes.count(shaderHash) == 0)
			return false;

		auto it = _vertexShaderIndexBufferFilters.find(shaderHash);
		if (it == _vertexShaderIndexBufferFilters.end() || it->second.empty())
			return true; // No IB filters — block entire vertex shader

		if (!isIndexed)
			return false;

		for (const auto& filter : it->second)
		{
			if (filter.filter_level == 1)
			{
				// Stable geometric match — no handles, buffer-allocation-invariant
				if (filter.index_count == indexCount &&
					filter.first_index == firstIndex &&
					filter.vertex_offset == vertexOffset &&
					filter.index_size == indexSize &&
					filter.vertex_buffer_stride == vertexBufferStride &&
					filter.vertex_buffer_offset == vertexBufferOffset)
				{
					return true;
				}
			}
			else
			{
				// Precise match (level 2) — handle-first with size fallback for old ini entries
				bool ibMatch = (filter.index_buffer_handle != 0)
					? (filter.index_buffer_handle == indexBufferHandle)
					: (filter.index_buffer_size == indexBufferSize);

				if (ibMatch &&
					filter.index_buffer_offset == indexBufferOffset &&
					filter.index_size == indexSize)
				{
					bool match = false;
					if (filter.index_count == 0 || indexCount == 0)
						match = true;
					else if (filter.index_count == indexCount &&
							 filter.first_index == firstIndex &&
							 filter.vertex_offset == vertexOffset)
						match = true;

					if (match)
					{
						if (filter.vertex_buffer_handle != 0 || filter.vertex_buffer_size != 0)
						{
							bool vbMatch = (filter.vertex_buffer_handle != 0)
								? (filter.vertex_buffer_handle == vertexBufferHandle)
								: (filter.vertex_buffer_size == vertexBufferSize);
							if (vbMatch &&
								filter.vertex_buffer_offset == vertexBufferOffset &&
								filter.vertex_buffer_stride == vertexBufferStride)
								return true;
						}
						else
						{
							return true;
						}
					}
				}
			}
		}
		return false;
	}


	bool ToggleGroup::isBlockedComputeShader(uint32_t shaderHash)
	{
		return _isActive && (_computeShaderHashes.count(shaderHash) == 1);
	}


	void ToggleGroup::clearHashes()
	{
		_pixelShaderHashes.clear();
		_vertexShaderHashes.clear();
		_computeShaderHashes.clear();
		_vertexShaderIndexBufferFilters.clear();
	}


	void ToggleGroup::setName(std::string newName)
	{
		if(newName.size()<=0)
		{
			return;
		}
		_name = newName;
	}


	void ToggleGroup::saveState(CDataFile& iniFile, int groupCounter) const
	{
		const std::string sectionRoot = "Group" + std::to_string(groupCounter);
		const std::string vertexHashesCategory = sectionRoot + "_VertexShaders";
		const std::string pixelHashesCategory = sectionRoot + "_PixelShaders";
		const std::string computeHashesCategory = sectionRoot + "_ComputeShaders";

		int counter = 0;
		for(const auto hash: _vertexShaderHashes)
		{
			iniFile.SetUInt("ShaderHash" + std::to_string(counter), hash, "", vertexHashesCategory);
			
			// Save index buffer filters for this vertex shader if there are any
			auto it = _vertexShaderIndexBufferFilters.find(hash);
			if (it != _vertexShaderIndexBufferFilters.end() && !it->second.empty())
			{
				iniFile.SetInt("ShaderHash" + std::to_string(counter) + "_IndexBufferFilterCount", it->second.size(), "", vertexHashesCategory);
				int filterIndex = 0;
				for (const auto& filter : it->second)
				{
					std::string keyPrefix = "ShaderHash" + std::to_string(counter) + "_IndexBufferFilter" + std::to_string(filterIndex) + "_";
					iniFile.SetValue(keyPrefix + "IndexBufferHandle", std::to_string(filter.index_buffer_handle), "", vertexHashesCategory);
					iniFile.SetValue(keyPrefix + "BufferSize", std::to_string(filter.index_buffer_size), "", vertexHashesCategory);
					iniFile.SetValue(keyPrefix + "BufferOffset", std::to_string(filter.index_buffer_offset), "", vertexHashesCategory);
					iniFile.SetUInt(keyPrefix + "IndexSize", filter.index_size, "", vertexHashesCategory);
					iniFile.SetUInt(keyPrefix + "IndexCount", filter.index_count, "", vertexHashesCategory);
					iniFile.SetUInt(keyPrefix + "FirstIndex", filter.first_index, "", vertexHashesCategory);
					iniFile.SetInt(keyPrefix + "VertexOffset", filter.vertex_offset, "", vertexHashesCategory);
					iniFile.SetValue(keyPrefix + "VertexBufferHandle", std::to_string(filter.vertex_buffer_handle), "", vertexHashesCategory);
					iniFile.SetValue(keyPrefix + "VertexBufferSize", std::to_string(filter.vertex_buffer_size), "", vertexHashesCategory);
					iniFile.SetValue(keyPrefix + "VertexBufferOffset", std::to_string(filter.vertex_buffer_offset), "", vertexHashesCategory);
					iniFile.SetUInt(keyPrefix + "VertexBufferStride", filter.vertex_buffer_stride, "", vertexHashesCategory);
					iniFile.SetUInt(keyPrefix + "FilterLevel", filter.filter_level, "", vertexHashesCategory);
					filterIndex++;
				}
			}
			else
			{
				iniFile.SetInt("ShaderHash" + std::to_string(counter) + "_IndexBufferFilterCount", 0, "", vertexHashesCategory);
			}
			counter++;
		}
		iniFile.SetUInt("AmountHashes", counter, "", vertexHashesCategory);

		counter=0;
		for(const auto hash: _pixelShaderHashes)
		{
			iniFile.SetUInt("ShaderHash" + std::to_string(counter), hash, "", pixelHashesCategory);
			counter++;
		}
		iniFile.SetUInt("AmountHashes", counter, "", pixelHashesCategory);

		counter = 0;
		for(const auto hash : _computeShaderHashes)
		{
			iniFile.SetUInt("ShaderHash" + std::to_string(counter), hash, "", computeHashesCategory);
			counter++;
		}
		iniFile.SetUInt("AmountHashes", counter, "", computeHashesCategory);

		iniFile.SetValue("Name", _name, "", sectionRoot);
		iniFile.SetUInt("ToggleKey", _keyData.getKeyForIniFile(), "", sectionRoot);
		iniFile.SetBool("IsActiveAtStartup", _isActiveAtStartup, "", sectionRoot);
	}


	void ToggleGroup::loadState(CDataFile& iniFile, int groupCounter)
	{
		if(groupCounter<0)
		{
			int amount = iniFile.GetInt("AmountHashes", "PixelShaders");
			for(int i = 0;i< amount;i++)
			{
				uint32_t hash = iniFile.GetUInt("ShaderHash" + std::to_string(i), "PixelShaders");
				if(hash!=UINT_MAX)
				{
					_pixelShaderHashes.emplace(hash);
				}
			}
			amount = iniFile.GetInt("AmountHashes", "VertexShaders");
			for(int i = 0;i< amount;i++)
			{
				uint32_t hash = iniFile.GetUInt("ShaderHash" + std::to_string(i), "VertexShaders");
				if(hash!=UINT_MAX)
				{
					_vertexShaderHashes.emplace(hash);
				}
			}
			amount = iniFile.GetInt("AmountHashes", "ComputeShaders");
			for(int i = 0; i < amount; i++)
			{
				uint32_t hash = iniFile.GetUInt("ShaderHash" + std::to_string(i), "ComputeShaders");
				if(hash != UINT_MAX)
				{
					_computeShaderHashes.emplace(hash);
				}
			}

			// done
			return;
		}

		const std::string sectionRoot = "Group" + std::to_string(groupCounter);
		const std::string vertexHashesCategory = sectionRoot + "_VertexShaders";
		const std::string pixelHashesCategory = sectionRoot + "_PixelShaders";
		const std::string computeHashesCategory = sectionRoot + "_ComputeShaders";

		int amountShaders = iniFile.GetInt("AmountHashes", vertexHashesCategory);
		for(int i = 0;i< amountShaders;i++)
		{
			uint32_t hash = iniFile.GetUInt("ShaderHash" + std::to_string(i), vertexHashesCategory);
			if(hash!=UINT_MAX)
			{
				_vertexShaderHashes.emplace(hash);
				
				// Load index buffer filters for this vertex shader
				int filterCount = iniFile.GetInt("ShaderHash" + std::to_string(i) + "_IndexBufferFilterCount", vertexHashesCategory);
				if (filterCount > 0 && filterCount != INT_MIN)
				{
					std::vector<IndexBufferFilter> filters;
					for (int filterIndex = 0; filterIndex < filterCount; filterIndex++)
					{
						std::string keyPrefix = "ShaderHash" + std::to_string(i) + "_IndexBufferFilter" + std::to_string(filterIndex) + "_";
						IndexBufferFilter filter;
					
						std::string ibHandleStr = iniFile.GetValue(keyPrefix + "IndexBufferHandle", vertexHashesCategory);
						std::string bufferSizeStr = iniFile.GetValue(keyPrefix + "BufferSize", vertexHashesCategory);
						std::string bufferOffsetStr = iniFile.GetValue(keyPrefix + "BufferOffset", vertexHashesCategory);
						
						filter.index_buffer_handle = ibHandleStr.empty() ? 0 : std::stoull(ibHandleStr);
						filter.index_buffer_size = bufferSizeStr.empty() ? 0 : std::stoull(bufferSizeStr);
						filter.index_buffer_offset = bufferOffsetStr.empty() ? 0 : std::stoull(bufferOffsetStr);
						filter.index_size = iniFile.GetUInt(keyPrefix + "IndexSize", vertexHashesCategory);
						filter.index_count = iniFile.GetUInt(keyPrefix + "IndexCount", vertexHashesCategory);
						filter.first_index = iniFile.GetUInt(keyPrefix + "FirstIndex", vertexHashesCategory);
						filter.vertex_offset = iniFile.GetInt(keyPrefix + "VertexOffset", vertexHashesCategory);
						
						std::string vbHandleStr = iniFile.GetValue(keyPrefix + "VertexBufferHandle", vertexHashesCategory);
						std::string vertexBufferSizeStr = iniFile.GetValue(keyPrefix + "VertexBufferSize", vertexHashesCategory);
						std::string vertexBufferOffsetStr = iniFile.GetValue(keyPrefix + "VertexBufferOffset", vertexHashesCategory);
						filter.vertex_buffer_handle = vbHandleStr.empty() ? 0 : std::stoull(vbHandleStr);
						filter.vertex_buffer_size = vertexBufferSizeStr.empty() ? 0 : std::stoull(vertexBufferSizeStr);
						filter.vertex_buffer_offset = vertexBufferOffsetStr.empty() ? 0 : std::stoull(vertexBufferOffsetStr);
						
						uint32_t vstride = iniFile.GetUInt(keyPrefix + "VertexBufferStride", vertexHashesCategory);
						filter.vertex_buffer_stride = (vstride == UINT_MAX) ? 0 : vstride;
						// DrawOccurrenceIndex is intentionally not loaded — replaced by resource handles

						uint32_t flevel = iniFile.GetUInt(keyPrefix + "FilterLevel", vertexHashesCategory);
						filter.filter_level = (flevel == UINT_MAX || flevel > 2) ? 2 : static_cast<uint8_t>(flevel);
						
						filters.push_back(filter);
					}
					_vertexShaderIndexBufferFilters[hash] = filters;
				}
			}
		}

		amountShaders = iniFile.GetInt("AmountHashes", pixelHashesCategory);
		for(int i = 0;i< amountShaders;i++)
		{
			uint32_t hash = iniFile.GetUInt("ShaderHash" + std::to_string(i), pixelHashesCategory);
			if(hash!=UINT_MAX)
			{
				_pixelShaderHashes.emplace(hash);
			}
		}

		amountShaders = iniFile.GetInt("AmountHashes", computeHashesCategory);
		for(int i = 0; i < amountShaders; i++)
		{
			uint32_t hash = iniFile.GetUInt("ShaderHash" + std::to_string(i), computeHashesCategory);
			if(hash != UINT_MAX)
			{
				_computeShaderHashes.emplace(hash);
			}
		}

		_name = iniFile.GetValue("Name", sectionRoot);
		if(_name.size()<=0)
		{
			_name = "Default";
		}
		const uint32_t toggleKeyValue = iniFile.GetUInt("ToggleKey", sectionRoot);
		if(toggleKeyValue == UINT_MAX)
		{
			_keyData.setKey(VK_CAPITAL, false, false, false);
		}
		else
		{
			_keyData.setKeyFromIniFile(toggleKeyValue);
		}
		_isActiveAtStartup = iniFile.GetBool("IsActiveAtStartup", sectionRoot);
		_isActive = _isActiveAtStartup;
	}
}
