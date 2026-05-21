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

#define IMGUI_DISABLE_INCLUDE_IMCONFIG_H
#define ImTextureID unsigned long long // Change ImGui texture ID type to that of a 'reshade::api::resource_view' handle

#include <imgui.h>
#include <reshade.hpp>
#include "crc32_hash.hpp"
#include "ShaderManager.h"
#include "CDataFile.h"
#include "ToggleGroup.h"
#include <vector>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <filesystem>
#include <mutex>

using namespace reshade::api;
using namespace ShaderToggler;

extern "C" __declspec(dllexport) const char *NAME = "Shader Toggler";
extern "C" __declspec(dllexport) const char *DESCRIPTION = "Add-on which allows you to define groups of game shaders to toggle on/off with one key press.";

struct __declspec(uuid("038B03AA-4C75-443B-A695-752D80797037")) CommandListDataContainer {
    uint64_t activePixelShaderPipeline;
    uint64_t activeVertexShaderPipeline;
	uint64_t activeComputeShaderPipeline;
	
	// Index buffer state
	uint64_t boundIndexBufferHandle;
	uint64_t boundIndexBufferOffset;
	uint32_t boundIndexBufferSize;
	uint32_t boundIndexSize;

	// Vertex buffer state
	uint64_t boundVertexBufferHandle;
	uint64_t boundVertexBufferOffset;
	uint32_t boundVertexBufferSize;
	uint32_t boundVertexBufferStride;
};

#define FRAMECOUNT_COLLECTION_PHASE_DEFAULT 250;
#define HASH_FILE_NAME	"ShaderToggler.ini"

static ShaderToggler::ShaderManager g_pixelShaderManager;
static ShaderToggler::ShaderManager g_vertexShaderManager;
static ShaderToggler::ShaderManager g_computeShaderManager;
static KeyData g_keyCollector;
static atomic_uint32_t g_activeCollectorFrameCounter = 0;
static std::vector<ToggleGroup> g_toggleGroups;
static atomic_int g_toggleGroupIdKeyBindingEditing = -1;
static atomic_int g_toggleGroupIdShaderEditing = -1;
static float g_overlayOpacity = 1.0f;
static int g_startValueFramecountCollectionPhase = FRAMECOUNT_COLLECTION_PHASE_DEFAULT;
static std::string g_iniFileName = "";

static std::map<uint32_t, std::vector<IndexBufferFilter>> g_collectedVertexIndexBuffers;
static std::map<uint32_t, std::vector<IndexBufferFilter>> g_markedVertexIndexBuffers;
static int g_activeHuntedIndexBufferIndex = -1;
static int g_hoveredHuntedIndexBufferIndex = -2;
static bool g_overlayMouseInside = false;
static bool g_editingGroupIsActive = false; // true when the editing group's toggle is ON (shaders are currently hidden by the group key)
static int g_filterLevel = 0;
static int g_selectedShaderTab = 0; // 0 = Vertex, 1 = Pixel, 2 = Compute
static bool g_forceSelectTab = false;
static std::mutex g_indexBufferMutex;

/// <summary>
/// Calculates a crc32 hash from the passed in shader bytecode. The hash is used to identity the shader in future runs.
/// </summary>
/// <param name="shaderData"></param>
/// <returns></returns>
static uint32_t calculateShaderHash(void* shaderData)
{
	if(nullptr==shaderData)
	{
		return 0;
	}

	const auto shaderDesc = *static_cast<shader_desc *>(shaderData);
	return compute_crc32(static_cast<const uint8_t *>(shaderDesc.code), shaderDesc.code_size);
}


/// <summary>
/// Adds a default group with VK_CAPITAL as toggle key. Only used if there aren't any groups defined in the ini file.
/// </summary>
void addDefaultGroup()
{
	ToggleGroup toAdd("Default", ToggleGroup::getNewGroupId());
	toAdd.setToggleKey(VK_CAPITAL, false, false, false);
	g_toggleGroups.push_back(toAdd);
}


/// <summary>
/// Loads the defined hashes and groups from the shaderToggler.ini file.
/// </summary>
void loadShaderTogglerIniFile()
{
	// Will assume it's started at the start of the application and therefore no groups are present.
	CDataFile iniFile;
	if(!iniFile.Load(g_iniFileName))
	{
		// not there
		return;
	}
	int groupCounter = 0;
	const int numberOfGroups = iniFile.GetInt("AmountGroups", "General");
	if(numberOfGroups==INT_MIN)
	{
		// old format file?
		addDefaultGroup();
		groupCounter=-1;	// enforce old format read for pre 1.0 ini file.
	}
	else
	{
		for(int i=0;i<numberOfGroups;i++)
		{
			g_toggleGroups.push_back(ToggleGroup("", ToggleGroup::getNewGroupId()));
		}
	}
	for(auto& group: g_toggleGroups)
	{
		group.loadState(iniFile, groupCounter);		// groupCounter is normally 0 or greater. For when the old format is detected, it's -1 (and there's 1 group).
		groupCounter++;
	}
}


/// <summary>
/// Saves the currently known toggle groups with their shader hashes to the shadertoggler.ini file
/// </summary>
void saveShaderTogglerIniFile()
{
	// format: first section with # of groups, then per group a section with pixel and vertex shaders, as well as their name and key value.
	// groups are stored with "Group" + group counter, starting with 0.
	CDataFile iniFile;
	iniFile.SetInt("AmountGroups", g_toggleGroups.size(), "",  "General");

	int groupCounter = 0;
	for(const auto& group: g_toggleGroups)
	{
		group.saveState(iniFile, groupCounter);
		groupCounter++;
	}
	iniFile.SetFileName(g_iniFileName);
	iniFile.Save();
}


static void onInitCommandList(command_list *commandList)
{
	commandList->create_private_data<CommandListDataContainer>();
}


static void onDestroyCommandList(command_list *commandList)
{
	commandList->destroy_private_data<CommandListDataContainer>();
}

static void onResetCommandList(command_list *commandList)
{
	CommandListDataContainer &commandListData = commandList->get_private_data<CommandListDataContainer>();
	commandListData.activePixelShaderPipeline = -1;
	commandListData.activeVertexShaderPipeline = -1;
	commandListData.activeComputeShaderPipeline = -1;
	commandListData.boundIndexBufferHandle = 0;
	commandListData.boundIndexBufferOffset = 0;
	commandListData.boundIndexBufferSize = 0;
	commandListData.boundIndexSize = 0;
	commandListData.boundVertexBufferHandle = 0;
	commandListData.boundVertexBufferOffset = 0;
	commandListData.boundVertexBufferSize = 0;
	commandListData.boundVertexBufferStride = 0;
}


static void onBindIndexBuffer(command_list *commandList, resource buffer, uint64_t offset, uint32_t index_size)
{
	if (nullptr == commandList)
	{
		return;
	}
	CommandListDataContainer &commandListData = commandList->get_private_data<CommandListDataContainer>();
	commandListData.boundIndexBufferHandle = buffer.handle;
	commandListData.boundIndexBufferOffset = offset;
	commandListData.boundIndexSize = index_size;
	if (buffer.handle != 0)
	{
		resource_desc desc = commandList->get_device()->get_resource_desc(buffer);
		commandListData.boundIndexBufferSize = static_cast<uint32_t>(desc.buffer.size);
	}
	else
	{
		commandListData.boundIndexBufferSize = 0;
	}
}

static void onBindVertexBuffers(command_list *commandList, uint32_t first, uint32_t count, const resource *buffers, const uint64_t *offsets, const uint32_t *strides)
{
	if (nullptr == commandList || nullptr == buffers)
	{
		return;
	}
	if (first == 0 && count > 0)
	{
		CommandListDataContainer &commandListData = commandList->get_private_data<CommandListDataContainer>();
		commandListData.boundVertexBufferHandle = buffers[0].handle;
		commandListData.boundVertexBufferOffset = offsets != nullptr ? offsets[0] : 0;
		commandListData.boundVertexBufferStride = strides != nullptr ? strides[0] : 0;
		if (buffers[0].handle != 0)
		{
			resource_desc desc = commandList->get_device()->get_resource_desc(buffers[0]);
			commandListData.boundVertexBufferSize = static_cast<uint32_t>(desc.buffer.size);
		}
		else
		{
			commandListData.boundVertexBufferSize = 0;
		}
	}
}


static void onInitPipeline(device *device, pipeline_layout, uint32_t subobjectCount, const pipeline_subobject *subobjects, pipeline pipelineHandle)
{
	// shader has been created, we will now create a hash and store it with the handle we got.
	for (uint32_t i = 0; i < subobjectCount; ++i)
	{
		switch (subobjects[i].type)
		{
			case pipeline_subobject_type::vertex_shader:
				g_vertexShaderManager.addHashHandlePair(calculateShaderHash(subobjects[i].data), pipelineHandle.handle);
				break;
			case pipeline_subobject_type::pixel_shader:
				g_pixelShaderManager.addHashHandlePair(calculateShaderHash(subobjects[i].data), pipelineHandle.handle);
				break;
			case pipeline_subobject_type::compute_shader:
				g_computeShaderManager.addHashHandlePair(calculateShaderHash(subobjects[i].data), pipelineHandle.handle);
				break;
		}
	}
}


static void onDestroyPipeline(device *device, pipeline pipelineHandle)
{
	g_pixelShaderManager.removeHandle(pipelineHandle.handle);
	g_vertexShaderManager.removeHandle(pipelineHandle.handle);
	g_computeShaderManager.removeHandle(pipelineHandle.handle);
}


static void displayIsPartOfToggleGroup()
{
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 0.0f, 1.0f));
	ImGui::SameLine();
	ImGui::Text(" Shader is part of this toggle group.");
	ImGui::PopStyleColor();
}


static void displayShaderManagerInfo(ShaderManager& toDisplay, const char* shaderType)
{
	if(toDisplay.isInHuntingMode())
	{
		ImGui::Text("# of %s shaders active: %d. # of %s shaders in group: %d", shaderType, toDisplay.getAmountShaderHashesCollected(), shaderType, toDisplay.getMarkedShaderCount());
		ImGui::Text("Current selected %s shader: %d / %d.", shaderType, toDisplay.getActiveHuntedShaderIndex(), toDisplay.getAmountShaderHashesCollected());
		if(toDisplay.isHuntedShaderMarked())
		{
			displayIsPartOfToggleGroup();
		}

		if (strcmp(shaderType, "pixel") == 0 || strcmp(shaderType, "compute") == 0 || (strcmp(shaderType, "vertex") == 0 && g_filterLevel == 0))
		{
			auto hashes = toDisplay.getCollectedShaderHashes();
			if (!hashes.empty())
			{
				static int last_pixel_index = -2;
				static int last_vertex_index = -2;
				static int last_compute_index = -2;

				int current_index = toDisplay.getActiveHuntedShaderIndex();
				bool selection_changed = false;
				if (strcmp(shaderType, "pixel") == 0)
				{
					selection_changed = (current_index != last_pixel_index);
					if (selection_changed) last_pixel_index = current_index;
				}
				else if (strcmp(shaderType, "vertex") == 0)
				{
					selection_changed = (current_index != last_vertex_index);
					if (selection_changed) last_vertex_index = current_index;
				}
				else if (strcmp(shaderType, "compute") == 0)
				{
					selection_changed = (current_index != last_compute_index);
					if (selection_changed) last_compute_index = current_index;
				}

				ImGui::Text("Active Shader Hashes (Left-Click to Select, Middle-Click to Mark):");
				char child_id[64];
				sprintf_s(child_id, "##scroll_%s", shaderType);
				float avail_y = ImGui::GetContentRegionAvail().y;
				float target_height = 150.0f;
				if (strcmp(shaderType, "vertex") == 0)
				{
					// Leave room for Filter Mode text below the vertex list
					target_height = avail_y - 80.0f;
				}
				else
				{
					// Fill remaining space for pixel/compute
					target_height = avail_y - 10.0f;
				}
				if (target_height < 150.0f) target_height = 150.0f;

				if (ImGui::BeginChild(child_id, ImVec2(0, target_height), true, ImGuiWindowFlags_HorizontalScrollbar))
				{
					for (int i = 0; i < (int)hashes.size(); i++)
					{
						uint32_t hash = hashes[i];
						bool is_selected = (current_index == i);
						bool is_marked = toDisplay.getMarkedShaderHashes().count(hash) == 1;

						char label[128];
						sprintf_s(label, "%s 0x%08X###shader_%d", is_marked ? "[X]" : "[ ]", hash, i);

						if (is_marked)
						{
							ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 0.0f, 1.0f)); // yellow
						}

						if (ImGui::Selectable(label, is_selected, ImGuiSelectableFlags_AllowDoubleClick))
						{
							toDisplay.setActiveHuntedShaderIndex(i);
							if (ImGui::IsMouseDoubleClicked(0) && strcmp(shaderType, "vertex") == 0)
							{
								// Double-click: drill down to index buffer list
								g_filterLevel = 1;
								g_activeHuntedIndexBufferIndex = -1;

								uint32_t activeVS = toDisplay.getActiveHuntedShaderHash();
								if (activeVS > 0)
								{
									std::lock_guard<std::mutex> lock(g_indexBufferMutex);
									if (g_collectedVertexIndexBuffers.find(activeVS) == g_collectedVertexIndexBuffers.end() ||
										g_collectedVertexIndexBuffers[activeVS].empty())
									{
										g_activeCollectorFrameCounter = g_startValueFramecountCollectionPhase;
									}
								}
							}
						}
						// Middle-click to toggle mark
						if (ImGui::IsItemClicked(2))
						{
							toDisplay.toggleMarkOnShader(hash);
						}

						if (is_marked)
						{
							ImGui::PopStyleColor();
						}

						if (is_selected && selection_changed)
						{
							ImGui::SetScrollHereY();
						}

						if (ImGui::IsItemHovered())
						{
							toDisplay.setHoveredHuntedShaderHash(hash);
						}
					}
					ImGui::EndChild();
				}
			}
			else
			{
				ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "No active %s shaders collected.", shaderType);
			}
		}
		
		if (strcmp(shaderType, "vertex") == 0)
		{
			uint32_t vsHash = toDisplay.getActiveHuntedShaderHash();
			if (vsHash > 0)
			{
				std::lock_guard<std::mutex> lock(g_indexBufferMutex);
				auto colIt = g_collectedVertexIndexBuffers.find(vsHash);
				int colCount = (colIt != g_collectedVertexIndexBuffers.end()) ? static_cast<int>(colIt->second.size()) : 0;
				
				auto markIt = g_markedVertexIndexBuffers.find(vsHash);
				int markCount = (markIt != g_markedVertexIndexBuffers.end()) ? static_cast<int>(markIt->second.size()) : 0;
				
				ImGui::Text("Filter Mode: ");
				ImGui::SameLine();
				if (g_filterLevel == 0)
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 0.8f, 1.0f, 1.0f));
					ImGui::Text("Vertex (Numpad 0 to drill down)");
					ImGui::PopStyleColor();
				}
				else if (g_filterLevel == 1)
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 1.0f, 0.4f, 1.0f));
					ImGui::Text("Index Stable (geometric parameters only)");
					ImGui::PopStyleColor();
				}
				else if (g_filterLevel == 2)
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.5f, 0.5f, 1.0f));
					ImGui::Text("Index Precise (geometric + resource handles)");
					ImGui::PopStyleColor();
				}

				if (g_filterLevel > 0)
				{
					ImGui::Text("Index buffer hunting: %d collected, %d marked.", colCount, markCount);
					if (colCount > 0)
					{
						static int last_ib_index = -3;
						int current_ib_index = g_activeHuntedIndexBufferIndex;
						bool ib_changed = (current_ib_index != last_ib_index);
						if (ib_changed)
						{
							last_ib_index = current_ib_index;
						}

						ImGui::Text("Active Index Buffers (Left-Click to Select, Middle-Click to Mark):");

						// Go Up button — returns to vertex shader level
						ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.20f, 0.35f, 0.55f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.50f, 0.75f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.15f, 0.28f, 0.45f, 1.0f));
						if (ImGui::Button("\xE2\x86\x91 Go Up (Back to Vertex Shaders)", ImVec2(-1, 0)))
						{
							g_filterLevel = 0;
							g_activeHuntedIndexBufferIndex = -1;
						}
						ImGui::PopStyleColor(3);
						float avail_y = ImGui::GetContentRegionAvail().y;
						float target_height = avail_y - 10.0f;
						if (target_height < 150.0f) target_height = 150.0f;

						if (ImGui::BeginChild("##scroll_ib", ImVec2(0, target_height), true, ImGuiWindowFlags_HorizontalScrollbar))
						{
							// All option
							bool is_all_selected = (current_ib_index == -1);
							bool is_all_marked = toDisplay.isHuntedShaderMarked() && 
												 (markIt == g_markedVertexIndexBuffers.end() || markIt->second.empty());
							
							char all_label[256];
							sprintf_s(all_label, "%s All (Entire Vertex Shader hidden)###all", is_all_marked ? "[X]" : "[ ]");
							
							if (is_all_marked)
							{
								ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 0.0f, 1.0f));
							}
							if (ImGui::Selectable(all_label, is_all_selected))
							{
								// Left-click: select only
								g_activeHuntedIndexBufferIndex = -1;
							}
							// Middle-click: toggle mark on "All"
							if (ImGui::IsItemClicked(2))
							{
								g_activeHuntedIndexBufferIndex = -1;
								if (!toDisplay.isHuntedShaderMarked())
								{
									toDisplay.toggleMarkOnHuntedShader();
								}
								else if (!is_all_marked)
								{
									if (markIt != g_markedVertexIndexBuffers.end())
									{
										markIt->second.clear();
									}
								}
								else
								{
									toDisplay.toggleMarkOnHuntedShader();
								}
							}
							if (is_all_marked)
							{
								ImGui::PopStyleColor();
							}
							if (is_all_selected && ib_changed)
							{
								ImGui::SetScrollHereY();
							}
							if (ImGui::IsItemHovered())
							{
								g_hoveredHuntedIndexBufferIndex = -1;
							}

							// Individual index buffers
							for (int i = 0; i < colCount; i++)
							{
								const auto& filter = colIt->second[i];
								bool is_selected = (current_ib_index == i);
								bool is_marked = false;
								if (markIt != g_markedVertexIndexBuffers.end())
								{
									is_marked = std::find(markIt->second.begin(), markIt->second.end(), filter) != markIt->second.end();
								}

								char filter_label[256];
								sprintf_s(filter_label, "%s IB %d: Size %llu, Offset %llu, Count %u###ib_%d",
										  is_marked ? "[X]" : "[ ]",
										  i + 1,
										  filter.index_buffer_size,
										  filter.index_buffer_offset,
										  filter.index_count,
										  i);

								if (is_marked)
								{
									ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 0.0f, 1.0f));
								}
								if (ImGui::Selectable(filter_label, is_selected))
								{
									// Left-click: select only
									g_activeHuntedIndexBufferIndex = i;
								}
								// Middle-click: toggle mark
								if (ImGui::IsItemClicked(2))
								{
									g_activeHuntedIndexBufferIndex = i;
									auto& marked = g_markedVertexIndexBuffers[vsHash];
									auto findIt = std::find(marked.begin(), marked.end(), filter);
									if (findIt != marked.end())
									{
										marked.erase(findIt);
									}
									else
									{
										marked.push_back(filter);
									}
									if (!toDisplay.isHuntedShaderMarked())
									{
										toDisplay.toggleMarkOnHuntedShader();
									}
								}
								if (is_marked)
								{
									ImGui::PopStyleColor();
								}
								if (is_selected && ib_changed)
								{
									ImGui::SetScrollHereY();
								}
								if (ImGui::IsItemHovered())
								{
									g_hoveredHuntedIndexBufferIndex = i;
								}
							}
							ImGui::EndChild();
						}
					}
					else
					{
						ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "No index buffers collected. Make sure the draw calls are running.");
					}
				}
				else
				{
					// display standard details when not in ib hunting
					ImGui::Text("Index buffer hunting: %d collected, %d marked.", colCount, markCount);
					if (g_activeHuntedIndexBufferIndex == -1)
					{
						ImGui::Text("Current selected index buffer: All (Entire Vertex Shader is hidden)");
					}
					else if (g_activeHuntedIndexBufferIndex < colCount)
					{
						const auto& filter = colIt->second[g_activeHuntedIndexBufferIndex];
						ImGui::Text("Current selected index buffer: %d / %d (Size: %llu, Offset: %llu, Count: %u)", 
									g_activeHuntedIndexBufferIndex + 1, colCount, 
									filter.index_buffer_size, filter.index_buffer_offset, filter.index_count);
						if (filter.vertex_buffer_handle != 0)
						{
							ImGui::Text("  Vertex Buffer - Handle: 0x%llX, Offset: %llu, Stride: %u",
										filter.vertex_buffer_handle, filter.vertex_buffer_offset, filter.vertex_buffer_stride);
						}
						
						bool isMarked = false;
						if (markIt != g_markedVertexIndexBuffers.end())
						{
							isMarked = std::find(markIt->second.begin(), markIt->second.end(), filter) != markIt->second.end();
						}
						if (isMarked)
						{
							ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 0.0f, 1.0f));
							ImGui::SameLine();
							ImGui::Text(" [Index buffer is marked]");
							ImGui::PopStyleColor();
						}
					}
				}
			}
		}
	}
}

static void displayShaderManagerStats(ShaderManager& toDisplay, const char* shaderType)
{
	ImGui::Text("# of pipelines with %s shaders: %d. # of different %s shaders gathered: %d.", shaderType, toDisplay.getPipelineCount(), shaderType, toDisplay.getShaderCount());
}


static const char* deviceApiToString(reshade::api::device_api api)
{
	switch (api)
	{
		case reshade::api::device_api::d3d9:   return "Direct3D 9";
		case reshade::api::device_api::d3d10:  return "Direct3D 10";
		case reshade::api::device_api::d3d11:  return "Direct3D 11";
		case reshade::api::device_api::d3d12:  return "Direct3D 12";
		case reshade::api::device_api::opengl: return "OpenGL";
		case reshade::api::device_api::vulkan: return "Vulkan";
		default:                               return "Unknown";
	}
}

static void onReshadeOverlay(reshade::api::effect_runtime *runtime)
{
	// Reset per-frame hover/overlay state. They will be re-set below if the overlay is open.
	g_pixelShaderManager.setHoveredHuntedShaderHash(0);
	g_vertexShaderManager.setHoveredHuntedShaderHash(0);
	g_computeShaderManager.setHoveredHuntedShaderHash(0);
	g_hoveredHuntedIndexBufferIndex = -2;
	g_overlayMouseInside = false;
	g_editingGroupIsActive = false;

	// Cache the editing group's active (toggle) state so the draw-call thread can read it lock-free.
	if (g_toggleGroupIdShaderEditing >= 0)
	{
		for (auto& group : g_toggleGroups)
		{
			if (group.getId() == g_toggleGroupIdShaderEditing)
			{
				g_editingGroupIsActive = group.isActive();
				break;
			}
		}
	}

	if(g_toggleGroupIdShaderEditing>=0)
	{
		ImGui::SetNextWindowBgAlpha(g_overlayOpacity);
		ImGui::SetNextWindowSize(ImVec2(450, 450), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Shader Toggler - Hunting", nullptr, 0))
		{
			ImGui::End();
			return;
		}
		// Track whether the mouse is inside the hunting overlay (including child windows / scrollable lists)
		g_overlayMouseInside = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		string editingGroupName = "";
		for(auto& group:g_toggleGroups)
		{
			if(group.getId()==g_toggleGroupIdShaderEditing)
			{
				editingGroupName = group.getName();
				break;
			}
		}

		// Display the active graphics API so the user can identify flickering causes per-API
		const char* apiName = deviceApiToString(runtime->get_device()->get_api());
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 0.9f, 1.0f, 1.0f)); // cyan
		ImGui::Text("Graphics API: %s", apiName);
		ImGui::PopStyleColor();
		ImGui::Separator();

		displayShaderManagerStats(g_vertexShaderManager, "vertex");
		displayShaderManagerStats(g_pixelShaderManager, "pixel");
		displayShaderManagerStats(g_computeShaderManager, "compute");

		if(g_activeCollectorFrameCounter > 0)
		{
			const uint32_t counterValue = g_activeCollectorFrameCounter;
			ImGui::Text("Collecting active shaders... frames to go: %d", counterValue);
		}
		else
		{
			if(g_vertexShaderManager.isInHuntingMode() || g_pixelShaderManager.isInHuntingMode() || g_computeShaderManager.isInHuntingMode())
			{
				ImGui::Text("Editing the shaders for group: %s", editingGroupName.c_str());
			}
			
			ImGuiTabBarFlags tab_bar_flags = ImGuiTabBarFlags_None;
			if (ImGui::BeginTabBar("ShaderTogglerTabs", tab_bar_flags))
			{
				ImGuiTabItemFlags vsFlags = ImGuiTabItemFlags_None;
				ImGuiTabItemFlags psFlags = ImGuiTabItemFlags_None;
				ImGuiTabItemFlags csFlags = ImGuiTabItemFlags_None;

				if (g_forceSelectTab)
				{
					if (g_selectedShaderTab == 0) vsFlags |= ImGuiTabItemFlags_SetSelected;
					else if (g_selectedShaderTab == 1) psFlags |= ImGuiTabItemFlags_SetSelected;
					else if (g_selectedShaderTab == 2) csFlags |= ImGuiTabItemFlags_SetSelected;
					
					g_forceSelectTab = false;
				}

				if (ImGui::BeginTabItem("Vertex Shaders", nullptr, vsFlags))
				{
					g_selectedShaderTab = 0;
					displayShaderManagerInfo(g_vertexShaderManager, "vertex");
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Pixel Shaders", nullptr, psFlags))
				{
					g_selectedShaderTab = 1;
					displayShaderManagerInfo(g_pixelShaderManager, "pixel");
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Compute Shaders", nullptr, csFlags))
				{
					g_selectedShaderTab = 2;
					displayShaderManagerInfo(g_computeShaderManager, "compute");
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
		}
		ImGui::End();
	}
}


static void onBindPipeline(command_list* commandList, pipeline_stage stages, pipeline pipelineHandle)
{
	if(nullptr != commandList && pipelineHandle.handle != 0)
	{
		const bool handleHasPixelShaderAttached = g_pixelShaderManager.isKnownHandle(pipelineHandle.handle);
		const bool handleHasVertexShaderAttached = g_vertexShaderManager.isKnownHandle(pipelineHandle.handle);
		const bool handleHasComputeShaderAttached = g_computeShaderManager.isKnownHandle(pipelineHandle.handle);
		if(!handleHasPixelShaderAttached && !handleHasVertexShaderAttached && !handleHasComputeShaderAttached)
		{
			// draw call with unknown handle, don't collect it
			return;
		}
		CommandListDataContainer& commandListData = commandList->get_private_data<CommandListDataContainer>();
		// always do the following code as that has to run for every bind on a pipeline:
		if(g_activeCollectorFrameCounter > 0)
		{
			// in collection mode
			if(handleHasPixelShaderAttached)
			{
				g_pixelShaderManager.addActivePipelineHandle(pipelineHandle.handle);
			}
			if(handleHasVertexShaderAttached)
			{
				g_vertexShaderManager.addActivePipelineHandle(pipelineHandle.handle);
			}
			if(handleHasComputeShaderAttached)
			{
				g_computeShaderManager.addActivePipelineHandle(pipelineHandle.handle);
			}
		}
		else
		{
			commandListData.activePixelShaderPipeline = handleHasPixelShaderAttached ? pipelineHandle.handle : commandListData.activePixelShaderPipeline;
			commandListData.activeVertexShaderPipeline = handleHasVertexShaderAttached ? pipelineHandle.handle : commandListData.activeVertexShaderPipeline;
			commandListData.activeComputeShaderPipeline = handleHasComputeShaderAttached ? pipelineHandle.handle : commandListData.activeComputeShaderPipeline;
		}
		if((stages & pipeline_stage::pixel_shader) == pipeline_stage::pixel_shader)
		{
			if(handleHasPixelShaderAttached)
			{
				if(g_activeCollectorFrameCounter > 0)
				{
					// in collection mode
					g_pixelShaderManager.addActivePipelineHandle(pipelineHandle.handle);
				}
				commandListData.activePixelShaderPipeline = pipelineHandle.handle;
			}
		}
		if((stages & pipeline_stage::vertex_shader) == pipeline_stage::vertex_shader)
		{
			if(handleHasVertexShaderAttached)
			{
				if(g_activeCollectorFrameCounter > 0)
				{
					// in collection mode
					g_vertexShaderManager.addActivePipelineHandle(pipelineHandle.handle);
				}
				commandListData.activeVertexShaderPipeline = pipelineHandle.handle;
			}
		}
		if((stages & pipeline_stage::compute_shader) == pipeline_stage::compute_shader)
		{
			if(handleHasComputeShaderAttached)
			{
				if(g_activeCollectorFrameCounter > 0)
				{
					// in collection mode
					g_computeShaderManager.addActivePipelineHandle(pipelineHandle.handle);
				}
				commandListData.activeComputeShaderPipeline = pipelineHandle.handle;
			}
		}
	}
}


/// <summary>
/// This function will return true if the command list specified has one or more shader hashes which are currently marked to be hidden. Otherwise false.
/// </summary>
/// <param name="commandList"></param>
/// <returns>true if the draw call has to be blocked</returns>
bool blockDrawCallForCommandList(command_list* commandList, bool isIndexed = false, uint32_t index_count = 0, uint32_t first_index = 0, int32_t vertex_offset = 0, bool isIndirect = false)
{
	if(nullptr==commandList)
	{
		return false;
	}

	CommandListDataContainer &commandListData = commandList->get_private_data<CommandListDataContainer>();
	uint32_t shaderHash = g_pixelShaderManager.getShaderHash(commandListData.activePixelShaderPipeline);
	bool blockCall = g_pixelShaderManager.isBlockedShader(shaderHash);
	for(auto& group : g_toggleGroups)
	{
		blockCall |= group.isBlockedPixelShader(shaderHash);
	}
	
	shaderHash = g_vertexShaderManager.getShaderHash(commandListData.activeVertexShaderPipeline);
	if (shaderHash > 0)
	{
		if (isIndexed && g_activeCollectorFrameCounter > 0 && commandListData.boundIndexBufferHandle != 0)
		{
			IndexBufferFilter filter;
			filter.index_buffer_handle = commandListData.boundIndexBufferHandle;
			filter.index_buffer_size = commandListData.boundIndexBufferSize;
			filter.index_buffer_offset = commandListData.boundIndexBufferOffset;
			filter.index_size = commandListData.boundIndexSize;
			filter.index_count = isIndirect ? 0 : index_count;
			filter.first_index = isIndirect ? 0 : first_index;
			filter.vertex_offset = isIndirect ? 0 : vertex_offset;
			filter.vertex_buffer_handle = commandListData.boundVertexBufferHandle;
			filter.vertex_buffer_size = commandListData.boundVertexBufferSize;
			filter.vertex_buffer_offset = commandListData.boundVertexBufferOffset;
			filter.vertex_buffer_stride = commandListData.boundVertexBufferStride;
			filter.filter_level = static_cast<uint8_t>(g_filterLevel == 0 ? 2 : g_filterLevel);

			std::lock_guard<std::mutex> lock(g_indexBufferMutex);
			auto& filters = g_collectedVertexIndexBuffers[shaderHash];
			if (std::find(filters.begin(), filters.end(), filter) == filters.end())
			{
				filters.push_back(filter);
			}
		}
		bool vsBlocked = false;
		if (g_vertexShaderManager.isInHuntingMode())
		{
			uint32_t activeVS = g_vertexShaderManager.getActiveHuntedShaderHash();
			uint32_t hoveredVS = g_vertexShaderManager.getHoveredHuntedShaderHash();

			// 1. Overlay-level preview: mouse inside the hunting overlay window.
			//    The preview inverts the group's current toggle state so the scene always shows
			//    the OPPOSITE of what the group is currently doing, letting you browse freely:
			//      Group ON  (shaders hidden)  → show all marked in scene, except the hovered item (hidden).
			//      Group OFF (shaders visible) → hide all marked in scene, except the hovered item (still hidden).
			//    The hovered item is ALWAYS hidden regardless of group state so its effect is always previewable.
			if (g_overlayMouseInside && g_filterLevel == 0)
			{
				// Hovered item is always hidden (preview its individual effect).
				if (hoveredVS > 0 && shaderHash == hoveredVS)
				{
					vsBlocked = true;
				}
				else if (g_editingGroupIsActive)
				{
					// Group is ON → temporarily show all other marked shaders (invert group effect).
					vsBlocked = false;
				}
				else
				{
					// Group is OFF → temporarily hide all other marked shaders (apply group effect for preview).
					// Reuse the standard marked-shader check so only actually-marked shaders are hidden.
					vsBlocked = g_vertexShaderManager.getMarkedShaderHashes().count(shaderHash) > 0;
				}
			}
			// 2. Overlay-level preview at Index Buffer level (g_filterLevel > 0)
			else if (g_overlayMouseInside && g_filterLevel > 0)
			{
				if (shaderHash == activeVS)
				{
					// Helper lambda: tests whether the current draw call matches a given IndexBufferFilter.
					auto drawCallMatchesFilter = [&](const IndexBufferFilter& filter) -> bool
					{
						if (g_filterLevel == 1)
						{
							return isIndexed &&
								filter.index_count == index_count &&
								filter.first_index == first_index &&
								filter.vertex_offset == vertex_offset &&
								filter.index_size == commandListData.boundIndexSize &&
								filter.vertex_buffer_stride == commandListData.boundVertexBufferStride &&
								filter.vertex_buffer_offset == commandListData.boundVertexBufferOffset;
						}
						if (g_filterLevel == 2)
						{
							bool ibMatch = (filter.index_buffer_handle != 0)
								? (commandListData.boundIndexBufferHandle == filter.index_buffer_handle)
								: (commandListData.boundIndexBufferSize == filter.index_buffer_size);
							if (!isIndexed || !ibMatch ||
								commandListData.boundIndexBufferOffset != filter.index_buffer_offset ||
								commandListData.boundIndexSize != filter.index_size)
								return false;
							bool match = isIndirect || filter.index_count == 0 ||
								(index_count == filter.index_count && first_index == filter.first_index && vertex_offset == filter.vertex_offset);
							if (!match) return false;
							if (filter.vertex_buffer_handle != 0 || filter.vertex_buffer_size != 0)
							{
								bool vbMatch = (filter.vertex_buffer_handle != 0)
									? (commandListData.boundVertexBufferHandle == filter.vertex_buffer_handle)
									: (commandListData.boundVertexBufferSize == filter.vertex_buffer_size);
								return vbMatch &&
									commandListData.boundVertexBufferOffset == filter.vertex_buffer_offset &&
									commandListData.boundVertexBufferStride == filter.vertex_buffer_stride;
							}
							return true;
						}
						return false;
					};

					if (g_hoveredHuntedIndexBufferIndex == -2)
					{
						// No item hovered — respect group state, but ONLY for draw calls that
						// match a marked IB filter. Unmarked draw calls always render normally.
						std::lock_guard<std::mutex> lock(g_indexBufferMutex);
						auto markIt = g_markedVertexIndexBuffers.find(shaderHash);
						if (markIt != g_markedVertexIndexBuffers.end() && !markIt->second.empty())
						{
							bool matchesMarked = false;
							for (const auto& mf : markIt->second)
							{
								if (drawCallMatchesFilter(mf)) { matchesMarked = true; break; }
							}
							vsBlocked = matchesMarked ? !g_editingGroupIsActive : false;
						}
						else
						{
							vsBlocked = false;
						}
					}
					else if (g_hoveredHuntedIndexBufferIndex == -1) // Hovering "All"
					{
						// "All" means the entire VS is marked as blocked — always hide it.
						vsBlocked = true;
					}
					else // Hovering a specific index buffer entry
					{
						std::lock_guard<std::mutex> lock(g_indexBufferMutex);
						auto colIt = g_collectedVertexIndexBuffers.find(shaderHash);
						if (colIt != g_collectedVertexIndexBuffers.end() && g_hoveredHuntedIndexBufferIndex < (int)colIt->second.size())
						{
							const auto& hoveredFilter = colIt->second[g_hoveredHuntedIndexBufferIndex];
							if (drawCallMatchesFilter(hoveredFilter))
							{
								// Hovered draw call → always hidden for preview.
								vsBlocked = true;
							}
							else
							{
								// Non-hovered draw call: only block if it matches a marked filter,
								// and only then respect the group toggle state.
								auto markIt = g_markedVertexIndexBuffers.find(shaderHash);
								if (markIt != g_markedVertexIndexBuffers.end() && !markIt->second.empty())
								{
									bool matchesMarked = false;
									for (const auto& mf : markIt->second)
									{
										if (drawCallMatchesFilter(mf)) { matchesMarked = true; break; }
									}
									vsBlocked = matchesMarked ? !g_editingGroupIsActive : false;
								}
								else
								{
									vsBlocked = false;
								}
							}
						}
					}
				}
				else
				{
					// Other vertex shaders render normally while inside the overlay.
					vsBlocked = false;
				}
			}
			// 3. Normal Hunting (mouse outside the overlay, or overlay not open)
			else
			{
				// Standard hunting blocking logic
				if (activeVS == shaderHash)
				{
					if (g_filterLevel == 0)
					{
						// Active VS is blocked (hidden) to identify it
						vsBlocked = true;
					}
					else
					{
						// Drill down active index buffer filter selection
						if (g_activeHuntedIndexBufferIndex == -1)
						{
							// All option
							std::lock_guard<std::mutex> lock(g_indexBufferMutex);
							auto markIt = g_markedVertexIndexBuffers.find(shaderHash);
							bool isAllMarked = g_vertexShaderManager.isHuntedShaderMarked() &&
											   (markIt == g_markedVertexIndexBuffers.end() || markIt->second.empty());
							vsBlocked = !isAllMarked;
						}
						else
						{
							std::lock_guard<std::mutex> lock(g_indexBufferMutex);
							auto it = g_collectedVertexIndexBuffers.find(shaderHash);
							if (it != g_collectedVertexIndexBuffers.end() && g_activeHuntedIndexBufferIndex < (int)it->second.size())
							{
								const auto& filter = it->second[g_activeHuntedIndexBufferIndex];
								bool matches = false;
								if (g_filterLevel == 1)
								{
									if (isIndexed &&
										filter.index_count == index_count &&
										filter.first_index == first_index &&
										filter.vertex_offset == vertex_offset &&
										filter.index_size == commandListData.boundIndexSize &&
										filter.vertex_buffer_stride == commandListData.boundVertexBufferStride &&
										filter.vertex_buffer_offset == commandListData.boundVertexBufferOffset)
									{
										matches = true;
									}
								}
								else if (g_filterLevel == 2)
								{
									bool ibMatch = (filter.index_buffer_handle != 0)
										? (commandListData.boundIndexBufferHandle == filter.index_buffer_handle)
										: (commandListData.boundIndexBufferSize == filter.index_buffer_size);

									if (isIndexed &&
										ibMatch &&
										commandListData.boundIndexBufferOffset == filter.index_buffer_offset &&
										commandListData.boundIndexSize == filter.index_size)
									{
										bool match = false;
										if (isIndirect || filter.index_count == 0)
										{
											match = true;
										}
										else if (index_count == filter.index_count &&
												 first_index == filter.first_index &&
												 vertex_offset == filter.vertex_offset)
										{
											match = true;
										}

										if (match)
										{
											if (filter.vertex_buffer_handle != 0 || filter.vertex_buffer_size != 0)
											{
												bool vbMatch = (filter.vertex_buffer_handle != 0)
													? (commandListData.boundVertexBufferHandle == filter.vertex_buffer_handle)
													: (commandListData.boundVertexBufferSize == filter.vertex_buffer_size);

												if (vbMatch &&
													commandListData.boundVertexBufferOffset == filter.vertex_buffer_offset &&
													commandListData.boundVertexBufferStride == filter.vertex_buffer_stride)
												{
													matches = true;
												}
											}
											else
											{
												matches = true;
											}
										}
									}
								}

								if (matches)
								{
									// Active selection block (hidden) to identify it
									vsBlocked = true;
								}
							}
						}
					}
				}
				
				// Standard marked filters checking for non-active or when we are not hovering/overriding
				if (!vsBlocked && g_vertexShaderManager.isHuntedShaderMarked() && g_vertexShaderManager.getMarkedShaderHashes().count(shaderHash))
				{
					std::lock_guard<std::mutex> lock(g_indexBufferMutex);
					auto it = g_markedVertexIndexBuffers.find(shaderHash);
					if (it == g_markedVertexIndexBuffers.end() || it->second.empty())
					{
						vsBlocked = true;
					}
					else
					{
						if (isIndexed)
						{
							for (const auto& filter : it->second)
							{
								if (filter.filter_level == 0)
								{
									vsBlocked = true;
									break;
								}
								else if (filter.filter_level == 1)
								{
									if (filter.index_count == index_count &&
										filter.first_index == first_index &&
										filter.vertex_offset == vertex_offset &&
										filter.index_size == commandListData.boundIndexSize &&
										filter.vertex_buffer_stride == commandListData.boundVertexBufferStride &&
										filter.vertex_buffer_offset == commandListData.boundVertexBufferOffset)
									{
										vsBlocked = true;
										break;
									}
								}
								else
								{
									bool ibMatch = (filter.index_buffer_handle != 0)
										? (commandListData.boundIndexBufferHandle == filter.index_buffer_handle)
										: (commandListData.boundIndexBufferSize == filter.index_buffer_size);

									if (ibMatch &&
										commandListData.boundIndexBufferOffset == filter.index_buffer_offset &&
										commandListData.boundIndexSize == filter.index_size)
									{
										bool match = false;
										if (isIndirect || filter.index_count == 0)
										{
											match = true;
										}
										else if (index_count == filter.index_count &&
												 first_index == filter.first_index &&
												 vertex_offset == filter.vertex_offset)
										{
											match = true;
										}

										if (match)
										{
											if (filter.vertex_buffer_handle != 0 || filter.vertex_buffer_size != 0)
											{
												bool vbMatch = (filter.vertex_buffer_handle != 0)
													? (commandListData.boundVertexBufferHandle == filter.vertex_buffer_handle)
													: (commandListData.boundVertexBufferSize == filter.vertex_buffer_size);

												if (vbMatch &&
													commandListData.boundVertexBufferOffset == filter.vertex_buffer_offset &&
													commandListData.boundVertexBufferStride == filter.vertex_buffer_stride)
												{
													vsBlocked = true;
													break;
												}
											}
											else
											{
												vsBlocked = true;
												break;
											}
										}
									}
								}
							}
						}
					}
				}
			}
		}
		
		if (!vsBlocked)
		{
			for (auto& group : g_toggleGroups)
			{
				if (group.isBlockedVertexShader(shaderHash, isIndexed,
												commandListData.boundIndexBufferHandle,
												commandListData.boundIndexBufferSize,
												commandListData.boundIndexBufferOffset,
												commandListData.boundIndexSize,
												index_count,
												first_index,
												vertex_offset,
												commandListData.boundVertexBufferHandle,
												commandListData.boundVertexBufferSize,
												commandListData.boundVertexBufferOffset,
												commandListData.boundVertexBufferStride))
				{
					vsBlocked = true;
					break;
				}
			}
		}
		
		blockCall |= vsBlocked;
	}

	shaderHash = g_computeShaderManager.getShaderHash(commandListData.activeComputeShaderPipeline);
	blockCall |= g_computeShaderManager.isBlockedShader(shaderHash);
	for(auto& group : g_toggleGroups)
	{
		blockCall |= group.isBlockedComputeShader(shaderHash);
	}
	return blockCall;
}

static bool onDraw(command_list* commandList, uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance)
{
	return blockDrawCallForCommandList(commandList, false, 0, 0, 0, false);
}

static bool onDrawIndexed(command_list* commandList, uint32_t index_count, uint32_t instance_count, uint32_t first_index, int32_t vertex_offset, uint32_t first_instance)
{
	return blockDrawCallForCommandList(commandList, true, index_count, first_index, vertex_offset, false);
}

static bool onDrawOrDispatchIndirect(command_list* commandList, indirect_command type, resource buffer, uint64_t offset, uint32_t draw_count, uint32_t stride)
{
	if (type == indirect_command::draw_indexed)
	{
		return blockDrawCallForCommandList(commandList, true, 0, 0, 0, true);
	}
	
	switch(type)
	{
		case indirect_command::unknown:
		case indirect_command::draw:
		case indirect_command::dispatch:
			return blockDrawCallForCommandList(commandList, false, 0, 0, 0, false);
	}
	return false;
}


static void onReshadePresent(effect_runtime* runtime)
{

	if(g_activeCollectorFrameCounter>0)
	{
		--g_activeCollectorFrameCounter;
	}

	for(auto& group: g_toggleGroups)
	{
		if(group.isToggleKeyPressed(runtime))
		{
			group.toggleActive();
			// if the group's shaders are being edited, it should toggle the ones currently marked.
			if(group.getId() == g_toggleGroupIdShaderEditing)
			{
				g_vertexShaderManager.toggleHideMarkedShaders();
				g_pixelShaderManager.toggleHideMarkedShaders();
				g_computeShaderManager.toggleHideMarkedShaders();
			}
		}
	}

	// hardcoded hunting keys.
	// If Ctrl is pressed too, it'll step to the next marked shader (if any)
	// Numpad 1: previous pixel shader
	// Numpad 2: next pixel shader
	// Numpad 3: mark current pixel shader as part of the toggle group
	// Numpad 4: previous vertex shader
	// Numpad 5: next vertex shader
	// Numpad 6: mark current vertex shader as part of the toggle group
	// Numpad 7: previous compute shader
	// Numpad 8: next compute shader
	// Numpad 9: mark current compute shader as part of the toggle group
	if(runtime->is_key_pressed(VK_NUMPAD1))
	{
		g_pixelShaderManager.huntPreviousShader(runtime->is_key_down(VK_CONTROL));
		g_selectedShaderTab = 1;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD2))
	{
		g_pixelShaderManager.huntNextShader(runtime->is_key_down(VK_CONTROL));
		g_selectedShaderTab = 1;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD3))
	{
		g_pixelShaderManager.toggleMarkOnHuntedShader();
		g_selectedShaderTab = 1;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD4))
	{
		if (g_filterLevel > 0)
		{
			uint32_t activeVS = g_vertexShaderManager.getActiveHuntedShaderHash();
			if (activeVS > 0)
			{
				std::lock_guard<std::mutex> lock(g_indexBufferMutex);
				auto it = g_collectedVertexIndexBuffers.find(activeVS);
				if (it != g_collectedVertexIndexBuffers.end() && !it->second.empty())
				{
					int count = static_cast<int>(it->second.size());
					if (g_activeHuntedIndexBufferIndex == -1)
					{
						g_activeHuntedIndexBufferIndex = count - 1;
					}
					else if (g_activeHuntedIndexBufferIndex == 0)
					{
						g_activeHuntedIndexBufferIndex = -1;
					}
					else
					{
						g_activeHuntedIndexBufferIndex--;
					}
				}
			}
		}
		else
		{
			g_vertexShaderManager.huntPreviousShader(runtime->is_key_down(VK_CONTROL));
			g_filterLevel = 0;
			g_activeHuntedIndexBufferIndex = -1;
		}
		g_selectedShaderTab = 0;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD5))
	{
		if (g_filterLevel > 0)
		{
			uint32_t activeVS = g_vertexShaderManager.getActiveHuntedShaderHash();
			if (activeVS > 0)
			{
				std::lock_guard<std::mutex> lock(g_indexBufferMutex);
				auto it = g_collectedVertexIndexBuffers.find(activeVS);
				if (it != g_collectedVertexIndexBuffers.end() && !it->second.empty())
				{
					int count = static_cast<int>(it->second.size());
					if (g_activeHuntedIndexBufferIndex == -1)
					{
						g_activeHuntedIndexBufferIndex = 0;
					}
					else if (g_activeHuntedIndexBufferIndex >= count - 1)
					{
						g_activeHuntedIndexBufferIndex = -1;
					}
					else
					{
						g_activeHuntedIndexBufferIndex++;
					}
				}
			}
		}
		else
		{
			g_vertexShaderManager.huntNextShader(runtime->is_key_down(VK_CONTROL));
			g_filterLevel = 0;
			g_activeHuntedIndexBufferIndex = -1;
		}
		g_selectedShaderTab = 0;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD6))
	{
		if (g_filterLevel > 0)
		{
			uint32_t activeVS = g_vertexShaderManager.getActiveHuntedShaderHash();
			if (activeVS > 0 && g_activeHuntedIndexBufferIndex >= 0)
			{
				std::lock_guard<std::mutex> lock(g_indexBufferMutex);
				auto it = g_collectedVertexIndexBuffers.find(activeVS);
				if (it != g_collectedVertexIndexBuffers.end() && g_activeHuntedIndexBufferIndex < it->second.size())
				{
					auto filter = it->second[g_activeHuntedIndexBufferIndex];
					filter.filter_level = static_cast<uint8_t>(g_filterLevel);
					auto& marked = g_markedVertexIndexBuffers[activeVS];
					auto findIt = std::find(marked.begin(), marked.end(), filter);
					if (findIt != marked.end())
					{
						marked.erase(findIt);
					}
					else
					{
						marked.push_back(filter);
					}
					
					if (!g_vertexShaderManager.isHuntedShaderMarked())
					{
						g_vertexShaderManager.toggleMarkOnHuntedShader();
					}
				}
			}
		}
		else
		{
			g_vertexShaderManager.toggleMarkOnHuntedShader();
		}
		g_selectedShaderTab = 0;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD0))
	{
		if (runtime->is_key_down(VK_MENU)) // Alt + Numpad 0: cycle backward
		{
			g_filterLevel--;
			if (g_filterLevel < 0)
			{
				g_filterLevel = 2;
			}
			if (g_filterLevel == 0)
			{
				g_activeHuntedIndexBufferIndex = -1;
			}
		}
		else // Numpad 0: cycle forward
		{
			g_filterLevel++;
			if (g_filterLevel > 2)
			{
				g_filterLevel = 0;
			}
			
			if (g_filterLevel == 0)
			{
				g_activeHuntedIndexBufferIndex = -1;
			}
			else if (g_filterLevel == 1)
			{
				// auto-start collection if no index buffers collected yet
				uint32_t activeVS = g_vertexShaderManager.getActiveHuntedShaderHash();
				if (activeVS > 0)
				{
					std::lock_guard<std::mutex> lock(g_indexBufferMutex);
					if (g_collectedVertexIndexBuffers.find(activeVS) == g_collectedVertexIndexBuffers.end() ||
					    g_collectedVertexIndexBuffers[activeVS].empty())
					{
						g_activeCollectorFrameCounter = g_startValueFramecountCollectionPhase;
					}
				}
			}
		}
		g_selectedShaderTab = 0;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD7))
	{
		g_computeShaderManager.huntPreviousShader(runtime->is_key_down(VK_CONTROL));
		g_selectedShaderTab = 2;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD8))
	{
		g_computeShaderManager.huntNextShader(runtime->is_key_down(VK_CONTROL));
		g_selectedShaderTab = 2;
		g_forceSelectTab = true;
	}
	if(runtime->is_key_pressed(VK_NUMPAD9))
	{
		g_computeShaderManager.toggleMarkOnHuntedShader();
		g_selectedShaderTab = 2;
		g_forceSelectTab = true;
	}
}


/// <summary>
/// Function which marks the end of a keybinding editing cycle
/// </summary>
/// <param name="acceptCollectedBinding"></param>
/// <param name="groupEditing"></param>
void endKeyBindingEditing(bool acceptCollectedBinding, ToggleGroup& groupEditing)
{
	if (acceptCollectedBinding && g_toggleGroupIdKeyBindingEditing == groupEditing.getId() && g_keyCollector.isValid())
	{
		groupEditing.setToggleKey(g_keyCollector);
	}
	g_toggleGroupIdKeyBindingEditing = -1;
	g_keyCollector.clear();
}


/// <summary>
/// Function which marks the start of a keybinding editing cycle for the passed in toggle group
/// </summary>
/// <param name="groupEditing"></param>
void startKeyBindingEditing(ToggleGroup& groupEditing)
{
	if (g_toggleGroupIdKeyBindingEditing == groupEditing.getId())
	{
		return;
	}
	if (g_toggleGroupIdKeyBindingEditing >= 0)
	{
		endKeyBindingEditing(false, groupEditing);
	}
	g_toggleGroupIdKeyBindingEditing = groupEditing.getId();
}


/// <summary>
/// Function which marks the end of a shader editing cycle for a given toggle group
/// </summary>
/// <param name="acceptCollectedShaderHashes"></param>
/// <param name="groupEditing"></param>
void endShaderEditing(bool acceptCollectedShaderHashes, ToggleGroup& groupEditing)
{
	if(acceptCollectedShaderHashes && g_toggleGroupIdShaderEditing == groupEditing.getId())
	{
		groupEditing.storeCollectedHashes(g_pixelShaderManager.getMarkedShaderHashes(), g_vertexShaderManager.getMarkedShaderHashes(), g_computeShaderManager.getMarkedShaderHashes(), g_markedVertexIndexBuffers);
		g_pixelShaderManager.stopHuntingMode();
		g_vertexShaderManager.stopHuntingMode();
		g_computeShaderManager.stopHuntingMode();
	}
	g_toggleGroupIdShaderEditing = -1;
	g_filterLevel = 0;
	
	{
		std::lock_guard<std::mutex> lock(g_indexBufferMutex);
		g_collectedVertexIndexBuffers.clear();
		g_markedVertexIndexBuffers.clear();
		g_activeHuntedIndexBufferIndex = -1;
	}
}


/// <summary>
/// Function which marks the start of a shader editing cycle for a given toggle group.
/// </summary>
/// <param name="groupEditing"></param>
void startShaderEditing(ToggleGroup& groupEditing)
{
	if(g_toggleGroupIdShaderEditing==groupEditing.getId())
	{
		return;
	}
	if(g_toggleGroupIdShaderEditing >= 0)
	{
		endShaderEditing(false, groupEditing);
	}
	g_toggleGroupIdShaderEditing = groupEditing.getId();
	g_filterLevel = 0;
	g_activeCollectorFrameCounter = g_startValueFramecountCollectionPhase;
	g_pixelShaderManager.startHuntingMode(groupEditing.getPixelShaderHashes());
	g_vertexShaderManager.startHuntingMode(groupEditing.getVertexShaderHashes());
	g_computeShaderManager.startHuntingMode(groupEditing.getComputeShaderHashes());
	g_selectedShaderTab = 0;
	g_forceSelectTab = true;

	{
		std::lock_guard<std::mutex> lock(g_indexBufferMutex);
		g_collectedVertexIndexBuffers.clear();
		g_markedVertexIndexBuffers = groupEditing.getVertexShaderIndexBufferFilters();
		g_activeHuntedIndexBufferIndex = -1;
	}

	// after copying them to the managers, we can now clear the group's shader.
	groupEditing.clearHashes();
}


static void showHelpMarker(const char* desc)
{
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered())
	{
		ImGui::BeginTooltip();
		ImGui::PushTextWrapPos(450.0f);
		ImGui::TextUnformatted(desc);
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}
}


static void displaySettings(reshade::api::effect_runtime* runtime)
{
	if(g_toggleGroupIdKeyBindingEditing >= 0)
	{
		// a keybinding is being edited. Read current pressed keys into the collector, cumulatively;
		g_keyCollector.collectKeysPressed(runtime);
	}

	if(ImGui::CollapsingHeader("General info and help"))
	{
		ImGui::PushTextWrapPos();
		ImGui::TextUnformatted("The Shader Toggler allows you to create one or more groups with shaders to toggle on/off. You can assign a keyboard shortcut (including using keys like Shift, Alt and Control) to each group, including a handy name. Each group can have one or more vertex or pixel shaders assigned to it. When you press the assigned keyboard shortcut, any draw calls using these shaders will be disabled, effectively hiding the elements in the 3D scene.");
		ImGui::TextUnformatted("\nThe following (hardcoded) keyboard shortcuts are used when you click a group's 'Change Shaders' button:");
		ImGui::TextUnformatted("* Numpad 1 and Numpad 2: previous/next pixel shader");
		ImGui::TextUnformatted("* Ctrl + Numpad 1 and Ctrl + Numpad 2: previous/next marked pixel shader in the group");
		ImGui::TextUnformatted("* Numpad 3: mark/unmark the current pixel shader as being part of the group");
		ImGui::TextUnformatted("* Numpad 4 and Numpad 5: previous/next vertex shader (in Vertex mode)");
		ImGui::TextUnformatted("* Ctrl + Numpad 4 and Ctrl + Numpad 5: previous/next marked vertex shader in the group");
		ImGui::TextUnformatted("* Numpad 6: mark/unmark the current vertex shader as being part of the group (in Vertex mode)");
		ImGui::TextUnformatted("* Numpad 0: cycle filter mode forward (Vertex -> Index Stable -> Index Precise)");
		ImGui::TextUnformatted("* Alt + Numpad 0: cycle filter mode backward");
		ImGui::TextUnformatted("* In Index filter modes, Numpad 4/5 cycles index buffers, and Numpad 6 marks the selected index buffer");
		ImGui::TextUnformatted("* Numpad 7 and Numpad 8: previous/next compute shader");
		ImGui::TextUnformatted("* Ctrl + Numpad 7 and Ctrl + Numpad 8: previous/next marked compute shader in the group");
		ImGui::TextUnformatted("* Numpad 9: mark/unmark the current compute shader as being part of the group");
		ImGui::TextUnformatted("\nWhen you step through the shaders, the current shader is disabled in the 3D scene so you can see if that's the shader you were looking for.");
		ImGui::TextUnformatted("When you're done, make sure you click 'Save all toggle groups' to preserve the groups you defined so next time you start your game they're loaded in and you can use them right away.");
		ImGui::PopTextWrapPos();
	}

	ImGui::AlignTextToFramePadding();
	if(ImGui::CollapsingHeader("Shader selection parameters", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::AlignTextToFramePadding();
		ImGui::PushItemWidth(ImGui::GetWindowWidth() * 0.5f);
		ImGui::SliderFloat("Overlay opacity", &g_overlayOpacity, 0.2f, 1.0f);
		ImGui::AlignTextToFramePadding();
		ImGui::SliderInt("# of frames to collect", &g_startValueFramecountCollectionPhase, 10, 1000);
		ImGui::SameLine();
		showHelpMarker("This is the number of frames the addon will collect active shaders. Set this to a high number if the shader you want to mark is only used occasionally. Only shaders that are used in the frames collected can be marked.");
		ImGui::PopItemWidth();
	}
	ImGui::Separator();

	if(ImGui::CollapsingHeader("List of Toggle Groups", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if(ImGui::Button(" New "))
		{
			addDefaultGroup();
		}
		ImGui::Separator();

		std::vector<ToggleGroup> toRemove;
		for(auto& group : g_toggleGroups)
		{
			ImGui::PushID(group.getId());
			ImGui::AlignTextToFramePadding();
			if(ImGui::Button("X"))
			{
				toRemove.push_back(group);
			}
			ImGui::SameLine();
			ImGui::Text(" %d ", group.getId());
			ImGui::SameLine();
			if(ImGui::Button("Edit"))
			{
				group.setEditing(true);
			}

			ImGui::SameLine();
			if(g_toggleGroupIdShaderEditing >= 0)
			{
				if(g_toggleGroupIdShaderEditing == group.getId())
				{
					if(ImGui::Button(" Done "))
					{
						endShaderEditing(true, group);
					}
				}
				else
				{
					ImGui::BeginDisabled(true);
					ImGui::Button("      ");
					ImGui::EndDisabled();
				}
			}
			else
			{
				if(ImGui::Button("Change shaders"))
				{
					ImGui::SameLine();
					startShaderEditing(group);
				}
			}
			ImGui::SameLine();
			ImGui::Text(" %s (%s%s)", group.getName().c_str(), group.getToggleKeyAsString().c_str(), group.isActive() ? ", is active" : "");
			if(group.isActiveAtStartup())
			{
				ImGui::SameLine();
				ImGui::Text(" (Active at startup)");
			}
			if(group.isEditing())
			{
				ImGui::Separator();
				ImGui::Text("Edit group %d", group.getId());

				// Name of group
				char tmpBuffer[150];
				const string& name = group.getName();
				strncpy_s(tmpBuffer, 150, name.c_str(), name.size());
				ImGui::PushItemWidth(ImGui::GetWindowWidth() * 0.7f);
				ImGui::AlignTextToFramePadding();
				ImGui::Text("Name");
				ImGui::SameLine(ImGui::GetWindowWidth() * 0.25f);
				ImGui::InputText("##Name", tmpBuffer, 149);
				group.setName(tmpBuffer);
				ImGui::PopItemWidth();

				// Key binding of group
				bool isKeyEditing = false;
				ImGui::PushItemWidth(ImGui::GetWindowWidth() * 0.5f);
				ImGui::AlignTextToFramePadding();
				ImGui::Text("Key shortcut");
				ImGui::SameLine(ImGui::GetWindowWidth() * 0.25f);
				string textBoxContents = (g_toggleGroupIdKeyBindingEditing == group.getId()) ? g_keyCollector.getKeyAsString() : group.getToggleKeyAsString();	// The 'press a key' is inside keycollector
				string toggleKeyName = group.getToggleKeyAsString();
				ImGui::InputText("##Key shortcut", (char*)textBoxContents.c_str(), textBoxContents.size(), ImGuiInputTextFlags_ReadOnly);
				if(ImGui::IsItemClicked())
				{
					startKeyBindingEditing(group);
				}
				if(g_toggleGroupIdKeyBindingEditing == group.getId())
				{
					isKeyEditing = true;
					ImGui::SameLine();
					if(ImGui::Button("OK"))
					{
						endKeyBindingEditing(true, group);
					}
					ImGui::SameLine();
					if(ImGui::Button("Cancel"))
					{
						endKeyBindingEditing(false, group);
					}
				}
				ImGui::PopItemWidth();

				ImGui::PushItemWidth(ImGui::GetWindowWidth() * 0.7f);
				ImGui::Text(" ");
				ImGui::SameLine(ImGui::GetWindowWidth() * 0.25f);
				bool isDefaultActive = group.isActiveAtStartup();
				ImGui::Checkbox("Is active at startup", &isDefaultActive);
				group.setIsActiveAtStartup(isDefaultActive);
				ImGui::PopItemWidth();

				if(!isKeyEditing)
				{
					if(ImGui::Button("OK"))
					{
						group.setEditing(false);
						g_toggleGroupIdKeyBindingEditing = -1;
						g_keyCollector.clear();
					}
				}
				ImGui::Separator();
			}

			ImGui::PopID();
		}
		if(toRemove.size() > 0)
		{
			// switch off keybinding editing or shader editing, if in progress
			g_toggleGroupIdKeyBindingEditing = -1;
			g_keyCollector.clear();
			g_toggleGroupIdShaderEditing = -1;
			g_pixelShaderManager.stopHuntingMode();
			g_vertexShaderManager.stopHuntingMode();
			g_computeShaderManager.stopHuntingMode();
			
			std::lock_guard<std::mutex> lock(g_indexBufferMutex);
			g_collectedVertexIndexBuffers.clear();
			g_markedVertexIndexBuffers.clear();
			g_activeHuntedIndexBufferIndex = -1;
		}
		for(const auto& group : toRemove)
		{
			std::erase(g_toggleGroups, group);
		}

		ImGui::Separator();
		if(g_toggleGroups.size() > 0)
		{
			if(ImGui::Button("Save all Toggle Groups"))
			{
				saveShaderTogglerIniFile();
			}
		}
	}
}


BOOL APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID)
{
	switch (fdwReason)
	{
	case DLL_PROCESS_ATTACH:
		{
			if(!reshade::register_addon(hModule))
			{
				return FALSE;
			}

			// We'll pass a nullptr for the module handle so we get the containing process' executable + path. We can't use the reshade's api as we don't have the runtime
			// and we can't use reshade's handle because under vulkan reshade is stored in a central space and therefore it won't get the folder of the exe (where the reshade dll is located as well).
			WCHAR buf[MAX_PATH];
			const std::filesystem::path dllPath = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf)) ? buf : std::filesystem::path();		// <installpath>/shadertoggler.addon64
			const std::filesystem::path basePath = dllPath.parent_path();																// <installpath>
			const std::string& hashFileName = HASH_FILE_NAME;
			g_iniFileName = (basePath / hashFileName).string();																			// <installpath>/shadertoggler.ini
			reshade::register_event<reshade::addon_event::init_pipeline>(onInitPipeline);
			reshade::register_event<reshade::addon_event::init_command_list>(onInitCommandList);
			reshade::register_event<reshade::addon_event::destroy_command_list>(onDestroyCommandList);
			reshade::register_event<reshade::addon_event::reset_command_list>(onResetCommandList);
			reshade::register_event<reshade::addon_event::destroy_pipeline>(onDestroyPipeline);
			reshade::register_event<reshade::addon_event::reshade_overlay>(onReshadeOverlay);
			reshade::register_event<reshade::addon_event::reshade_present>(onReshadePresent);
			reshade::register_event<reshade::addon_event::bind_pipeline>(onBindPipeline);
			reshade::register_event<reshade::addon_event::bind_index_buffer>(onBindIndexBuffer);
			reshade::register_event<reshade::addon_event::bind_vertex_buffers>(onBindVertexBuffers);
			reshade::register_event<reshade::addon_event::draw>(onDraw);
			reshade::register_event<reshade::addon_event::draw_indexed>(onDrawIndexed);
			reshade::register_event<reshade::addon_event::draw_or_dispatch_indirect>(onDrawOrDispatchIndirect);
			reshade::register_overlay(nullptr, &displaySettings);
			loadShaderTogglerIniFile();
		}
		break;
	case DLL_PROCESS_DETACH:
		reshade::unregister_event<reshade::addon_event::reshade_present>(onReshadePresent);
		reshade::unregister_event<reshade::addon_event::destroy_pipeline>(onDestroyPipeline);
		reshade::unregister_event<reshade::addon_event::init_pipeline>(onInitPipeline);
		reshade::unregister_event<reshade::addon_event::reshade_overlay>(onReshadeOverlay);
		reshade::unregister_event<reshade::addon_event::bind_pipeline>(onBindPipeline);
		reshade::unregister_event<reshade::addon_event::bind_index_buffer>(onBindIndexBuffer);
		reshade::unregister_event<reshade::addon_event::bind_vertex_buffers>(onBindVertexBuffers);
		reshade::unregister_event<reshade::addon_event::draw>(onDraw);
		reshade::unregister_event<reshade::addon_event::draw_indexed>(onDrawIndexed);
		reshade::unregister_event<reshade::addon_event::draw_or_dispatch_indirect>(onDrawOrDispatchIndirect);
		reshade::unregister_event<reshade::addon_event::init_command_list>(onInitCommandList);
		reshade::unregister_event<reshade::addon_event::destroy_command_list>(onDestroyCommandList);
		reshade::unregister_event<reshade::addon_event::reset_command_list>(onResetCommandList);
		reshade::unregister_overlay(nullptr, &displaySettings);
		reshade::unregister_addon(hModule);
		break;
	}

	return TRUE;
}
