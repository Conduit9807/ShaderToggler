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
#pragma once

#include <string>
#include <unordered_set>
#include <map>
#include <vector>

#include "CDataFile.h"
#include "KeyData.h"

namespace ShaderToggler
{
	struct IndexBufferFilter
	{
		uint64_t index_buffer_size;
		uint64_t index_buffer_offset;
		uint32_t index_size;
		uint32_t index_count;
		uint32_t first_index;
		int32_t vertex_offset;

		// Resource handles — stable within a frame, camera-invariant, no occurrence ordering needed
		uint64_t index_buffer_handle = 0;
		uint64_t vertex_buffer_handle = 0;
		uint64_t vertex_buffer_size = 0;
		uint64_t vertex_buffer_offset = 0;
		uint32_t vertex_buffer_stride = 0;

		/// <summary>
		/// Determines which criteria are used when matching this filter against live draw calls.
		/// 0 = Vertex Only  (entire vertex shader blocked, this filter is unused)
		/// 1 = Index Stable (geometric params only — first_index, index_count, vertex_offset, index_size, vb_stride, vb_offset)
		/// 2 = Index Precise (stable params + resource handles — maximum precision, may not match transient buffers)
		/// </summary>
		uint8_t filter_level = 2;

		bool operator==(const IndexBufferFilter& other) const
		{
			if (filter_level != other.filter_level) return false;
			if (filter_level == 1)
			{
				// Stable geometric match: handles intentionally excluded
				return index_count == other.index_count &&
				       first_index == other.first_index &&
				       vertex_offset == other.vertex_offset &&
				       index_size == other.index_size &&
				       vertex_buffer_stride == other.vertex_buffer_stride &&
				       vertex_buffer_offset == other.vertex_buffer_offset;
			}
			// Precise match (level 2): include resource handles
			return index_buffer_handle == other.index_buffer_handle &&
			       index_buffer_offset == other.index_buffer_offset &&
			       index_size == other.index_size &&
			       index_count == other.index_count &&
			       first_index == other.first_index &&
			       vertex_offset == other.vertex_offset &&
			       vertex_buffer_handle == other.vertex_buffer_handle &&
			       vertex_buffer_offset == other.vertex_buffer_offset &&
			       vertex_buffer_stride == other.vertex_buffer_stride;
		}
	};

	class ToggleGroup
	{
	public:
		ToggleGroup(std::string name, int Id);

		static int getNewGroupId();

		void setToggleKey(uint8_t newKeyValue, bool shiftRequired, bool altRequired, bool ctrlRequired);
		void setToggleKey(KeyData newData);
		void setName(std::string newName);
		/// <summary>
		/// Writes the shader hashes, name and toggle key to the ini file specified, using a Group + groupCounter section.
		/// </summary>
		/// <param name="iniFile"></param>
		/// <param name="groupCounter"></param>
		void saveState(CDataFile& iniFile, int groupCounter) const;
		/// <summary>
		/// Loads the shader hashes, name and toggle key from the ini file specified, using a Group + groupCounter section.
		/// </summary>
		/// <param name="iniFile"></param>
		/// <param name="groupCounter">if -1, the ini file is in the pre-1.0 format</param>
		void loadState(CDataFile& iniFile, int groupCounter);
		void storeCollectedHashes(const std::unordered_set<uint32_t> pixelShaderHashes,
		                          const std::unordered_set<uint32_t> vertexShaderHashes,
		                          const std::unordered_set<uint32_t> computeShaderHashes,
		                          const std::map<uint32_t, std::vector<IndexBufferFilter>>& vertexShaderIndexBufferFilters);
		bool isBlockedPixelShader(uint32_t shaderHash);
		bool isBlockedVertexShader(uint32_t shaderHash, bool isIndexed, uint64_t indexBufferHandle, uint64_t indexBufferSize, uint64_t indexBufferOffset, uint32_t indexSize, uint32_t indexCount, uint32_t firstIndex, int32_t vertexOffset,
		                          uint64_t vertexBufferHandle = 0, uint64_t vertexBufferSize = 0, uint64_t vertexBufferOffset = 0, uint32_t vertexBufferStride = 0);
		bool isBlockedComputeShader(uint32_t shaderHash);
		void clearHashes();

		void toggleActive() { _isActive = !_isActive;}
		void setIsActiveAtStartup(bool newValue) { _isActiveAtStartup = newValue; }
		void setEditing(bool isEditing) { _isEditing = isEditing;}

		std::string getToggleKeyAsString() { return _keyData.getKeyAsString();}
		uint8_t getToggleKey() { return _keyData.getKeyCode();}
		std::string getName() { return _name;}
		bool isActiveAtStartup() { return _isActiveAtStartup; }
		bool isActive() { return _isActive;}
		bool isEditing() { return _isEditing;}
		bool isEmpty() const { return _vertexShaderHashes.size() <= 0 && _pixelShaderHashes.size() <= 0 && _computeShaderHashes.size() <= 0; }
		int getId() const { return _id; }
		std::unordered_set<uint32_t> getPixelShaderHashes() const { return _pixelShaderHashes;}
		std::unordered_set<uint32_t> getVertexShaderHashes() const { return _vertexShaderHashes;}
		std::unordered_set<uint32_t> getComputeShaderHashes() const { return _computeShaderHashes; }
		std::map<uint32_t, std::vector<IndexBufferFilter>> getVertexShaderIndexBufferFilters() const { return _vertexShaderIndexBufferFilters; }
		bool isToggleKeyPressed(const reshade::api::effect_runtime* runtime) { return _keyData.isKeyPressed(runtime);}
		
		bool operator==(const ToggleGroup& rhs)
		{
		    return getId() == rhs.getId();
		}

	private:
		int _id;
		std::string	_name;
		KeyData _keyData;
		std::unordered_set<uint32_t> _vertexShaderHashes;
		std::unordered_set<uint32_t> _pixelShaderHashes;
		std::unordered_set<uint32_t> _computeShaderHashes;
		std::map<uint32_t, std::vector<IndexBufferFilter>> _vertexShaderIndexBufferFilters;
		bool _isActive;				// true means the group is actively toggled (so the hashes have to be hidden).
		bool _isEditing;			// true means the group is actively edited (name, key)
		bool _isActiveAtStartup;	// true means the group is active when the host game is started and the toggler has loaded the groups.
	};
}
