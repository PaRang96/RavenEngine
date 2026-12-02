#include "Raven/Renderer/Vulkan/VulkanContext.hpp"

#include "Renderer/Vulkan/VulkanInstance.hpp"
#include "Renderer/Vulkan/VulkanMemory.hpp"
#include "Renderer/Vulkan/VulkanUploadBatch.hpp"
#include "Renderer/Vulkan/VulkanDebugMessenger.hpp"
#include "Renderer/Vulkan/VulkanSurface.hpp"
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"
#include "Renderer/Vulkan/VulkanTexture.hpp"
#include "Renderer/Vulkan/VulkanTextureDescriptors.hpp"
#include "Renderer/Vulkan/VulkanSwapchain.hpp"
#include "Renderer/Vulkan/VulkanFrameRenderer.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanShaderModule.hpp"
#include "Renderer/Shaders/ShaderLibrary.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/LitShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/FrameTrace.hpp"
#include "Renderer/Vulkan/VulkanDrawQueue.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"
#include "Renderer/Vulkan/VulkanDepthRange.hpp"
#include "Renderer/Vulkan/VulkanSmaaTextures.hpp"
#include "Renderer/Vulkan/VulkanEnvironment.hpp"
#include "Renderer/Vulkan/VulkanExposure.hpp"
#include "Renderer/Vulkan/VulkanLights.hpp"
#include "Renderer/RenderWorldState.hpp"

#include "Raven/Core/Log.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/Platform/Window.hpp"
#include "Raven/Renderer/CameraView.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <format>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Raven
{
	namespace
	{
		template<typename Resource>
		struct ResourceSlot
		{
			std::shared_ptr<Resource> Owner;
			std::uint64_t Generation = 0;
			bool Managed = false;
			bool Alive = false;
		};

		template<typename Resource>
		std::size_t ReserveResourceSlot(std::vector<ResourceSlot<Resource>>& resources)
		{
			for (std::size_t index = 0; index < resources.size(); ++index)
				if (!resources[index].Owner && resources[index].Generation != std::numeric_limits<std::uint64_t>::max())
					return index;
			resources.emplace_back();
			return resources.size() - 1;
		}

		const char* PresentModeName(PresentMode mode) noexcept
		{
			switch (mode)
			{
			case PresentMode::Mailbox: return "mailbox";
			case PresentMode::Immediate: return "immediate";
			default: return "fifo";
			}
		}

		std::uint64_t AllocateMeshContextId()
		{
			static std::mutex mutex;
			static std::uint64_t lastId = 0;
			const std::scoped_lock lock(mutex);
			if (lastId == std::numeric_limits<std::uint64_t>::max())
				throw std::overflow_error("Mesh context identity exhausted");
			return ++lastId;
		}
	}

	struct VulkanContext::Impl
	{
		Impl(const Window& window, const RendererConfig& config);
		~Impl();

		bool PrepareSwapchain();
		void ResetSwapchain();
		void ApplyShaderReloads();
		void UpdateLitBuild();
		VulkanFrameRenderer::LitShaders GetLitShaders() const;
		void CollectResources() noexcept;
		std::size_t CreateMeshSlot(std::span<const ColorVertex> vertices,
			std::span<const std::uint32_t> indices, bool managed);
		std::size_t CreateTextureSlot(const TextureDesc& description, bool managed, TextureUse use = TextureUse::Engine);
		const VulkanTexture& CreateTexture(const TextureDesc& description);

		std::optional<RenderedCameraView> DrawFrameWithView(const CameraViewBuilder& buildView,
			RenderWorld* world, const VulkanGpuScene::MeshResolver& resolveMesh, const SceneLighting& lighting = {},
			std::span<const DebugLineVertex> debugLines = {}, const OverlayFrame& overlay = {});

		const std::uint64_t m_MeshContextId = AllocateMeshContextId();
		const Window& m_Window;
		const RendererConfig m_Config;
		const std::filesystem::path m_ShaderDirectory;
		// Every engine program's SPIR-V; watched compiles replace it (docs/HotReloadDesign.md, H2).
		ShaderLibrary m_Shaders;
		// Published shader changes, logged once their first frame is presented.
		struct ShaderReloadReport
		{
			const char* Group;
			std::string Programs;
			std::string Trigger;
			double CompileMs;
			double PipelineMs;
		};
		std::vector<ShaderReloadReport> m_ShaderReports;
		RenderView m_View = RenderView::Shaded;
		// The sun's shadow at high quality until the quality settings choose it (docs/VisualQualityDesign.md, T15).
		ShadowSettings m_ShadowSettings;
		// SMAA's precomputed textures, uploaded once when SMAA is chosen (T18).
		const VulkanTexture* m_SmaaArea = nullptr;
		const VulkanTexture* m_SmaaSearch = nullptr;
		VulkanFrameRenderer::AntiAliasingSetup GetAntiAliasingSetup()
		{
			VulkanFrameRenderer::AntiAliasingSetup setup;
			setup.Mode = m_Config.Smoothing;
			if (setup.Mode == AntiAliasing::Smaa)
			{
				if (!m_SmaaArea)
				{
					const auto area = GetSmaaAreaTexture();
					const auto search = GetSmaaSearchTexture();
					m_SmaaArea = &CreateTexture({ area.Width, area.Height, area.Pixels, TextureColorSpace::Linear });
					m_SmaaSearch = &CreateTexture({ search.Width, search.Height, search.Pixels, TextureColorSpace::Linear });
				}
				setup.SmaaArea = m_SmaaArea->GetBindlessIndex();
				setup.SmaaSearch = m_SmaaSearch->GetBindlessIndex();
			}
			return setup;
		}
		// Temporal anti-aliasing's jitter step and the camera it last drew (V-C).
		std::uint64_t m_TemporalFrame = 0;
		std::optional<Mat4> m_PreviousViewProjection;

		// Owners are destroyed in reverse declaration order.
		VulkanInstance m_Instance;
		std::optional<VulkanDebugMessenger> m_DebugMessenger;
		VulkanSurface m_Surface;
		VulkanPhysicalDevice m_PhysicalDevice;
		VulkanDevice m_Device;
		// Mesh data returns its ranges here, including retired data dropped by the timeline (R6).
		VulkanMeshPool m_MeshPool;
		std::vector<ResourceSlot<VulkanMesh>> m_Meshes;
		// The quad every sprite draws on (docs/RenderingContentDesign.md, B0 contract 4).
		MeshHandle m_SpriteMesh;
		std::vector<ResourceSlot<VulkanTexture>> m_Textures;
		VulkanTextureDescriptors m_TextureDescriptors;
		// Pipelines retained across passes use it, so it outlives the timeline and the pass (R4).
		VulkanFrameLayout m_FrameLayout;
		const VulkanTexture* m_WhiteTexture = nullptr;
		// Outlives the pass and swapchain; retired resources drop before the stores above (R3).
		VulkanFrameTimeline m_Timeline;
		// Texture contents created between frames, submitted just before the next one (B0 contract 5).
		VulkanUploadBatch m_Uploads;
		const std::chrono::steady_clock::time_point m_ClockStart = std::chrono::steady_clock::now();
		std::optional<std::chrono::steady_clock::time_point> m_LastFrame;
		// GPU-driven lit meshes (docs/GpuDrivenDesign.md, G2/G5); the pass borrows it.
		VulkanGpuScene m_GpuScene;
		// The camera's drawn depth range, which fits the shadow cascades (docs/VisualQualityDesign.md, T8).
		VulkanDepthRange m_DepthRange;
		// The sky's maps (V4).
		VulkanEnvironment m_Environment;
		// Automatic exposure's histogram, and the EV100 the camera has adapted to (V5).
		VulkanExposure m_Exposure;
		std::optional<float> m_AdaptedEv100;
		// The local lights and their clusters (V6).
		VulkanLights m_Lights;
		// Ambient occlusion's compute passes (V7).
		VulkanAmbientOcclusion m_Ambient;
		VulkanEnvironment::Programs GetEnvironmentPrograms(const std::vector<ShaderLibrary::Candidate>* candidates = nullptr);
		// Bumped when managed mesh contents are swapped or released; the GPU scene's resident mesh
		// table re-resolves on a change (B0 contract 3).
		std::uint64_t m_MeshRevision = 0;
		std::optional<VulkanSwapchain> m_Swapchain;
		// The overlay's texture regions for the next frame, resolved from their handles.
		std::vector<VulkanDrawQueue::TextureUpload> m_ResolvedUploads;
		std::optional<VulkanFrameRenderer> m_Renderer;
		VulkanDrawQueue m_DrawQueue;
		std::uint64_t m_FramebufferRevision = 0;
		bool m_HasPresentedFrame = false;

		// Lit pipelines (every view) build on a worker; a resize may retire the pass meanwhile.
		struct LitPipelineResult
		{
			std::shared_ptr<const VulkanFrameRenderer::LitPipelines> Pipelines;
			double BuildMs;
		};
		struct LitPipelineBuild
		{
			std::vector<ShaderLibrary::Candidate> Shaders;
			VulkanFrameRenderer::LitPipelineFactory Factory;
			std::future<LitPipelineResult> Result;
		};
		// Lit candidates waiting for the build in progress.
		std::vector<ShaderLibrary::Candidate> m_LitQueued;
		std::optional<LitPipelineBuild> m_LitBuild;
		// Material shader pipelines by key minus one (B0 contract 7).
		struct MaterialPipeline
		{
			AssetId Shader;
			std::uint64_t Revision = 0;
			std::vector<std::uint32_t> Words;
			// The material's vertex program when it moves vertices; empty for the engine's.
			std::vector<std::uint32_t> VertexWords;
			std::shared_ptr<const VulkanColorPipeline> Pipeline;
			// Its shadow caster when it moves vertices (docs/VisualQualityDesign.md, T8).
			std::shared_ptr<const VulkanColorPipeline> Shadow;
			std::shared_ptr<const VulkanColorPipeline> Depth;
			// What the pipeline was built from; a difference rebuilds it.
			std::uint64_t BuiltRevision = 0;
			std::uint64_t BuiltVertex = 0;
			VkFormat BuiltColor = VK_FORMAT_UNDEFINED;
			bool Attempted = false;
		};
		std::vector<MaterialPipeline> m_MaterialPipelines;
		// Changes whenever the lit vertex shader is replaced, which every material pipeline uses.
		std::uint64_t m_LitVertexGeneration = 1;
		void UpdateMaterialPipelines();
		// Pipelines kept across swapchain recreation while attachment formats match (R2).
		std::optional<VulkanFrameRenderer::Pipelines> m_RetainedPipelines;
	};

	VulkanContext::Impl::Impl(const Window& window, const RendererConfig& config)
		: m_Window(window),
		  m_Config(config),
		  m_ShaderDirectory(Paths::GetShaderPath()),
		  m_Shaders(m_ShaderDirectory),
		  m_Instance(m_Window.GetRequiredVulkanInstanceExtensions()),
#ifdef RAVEN_ENABLE_VALIDATION
		  m_DebugMessenger(std::in_place, m_Instance),
#endif
		  m_Surface(m_Instance, m_Window),
		  m_PhysicalDevice(SelectVulkanPhysicalDevice(
			  m_Instance.Get(), m_Surface.Get(), config.Gpu)),
		  m_Device(m_PhysicalDevice, m_Instance.Get()),
		  m_MeshPool(m_Device, m_PhysicalDevice),
		  m_TextureDescriptors(m_Device, m_PhysicalDevice.MaxAnisotropy),
		  m_FrameLayout(m_Device),
		  m_Timeline(m_Device),
		  m_Uploads(m_Device, m_PhysicalDevice, m_Timeline),
		  m_GpuScene(m_Device, m_PhysicalDevice, m_Timeline,
			  m_Shaders.Get(ShaderProgram::Scatter), m_Shaders.Get(ShaderProgram::Cull)),
		  m_DepthRange(m_Device, m_PhysicalDevice, m_Timeline, m_TextureDescriptors.GetBindlessLayout(),
			  m_Shaders.Get(ShaderProgram::DepthRange)),
		  m_Environment(m_Device, m_PhysicalDevice, m_Timeline, m_TextureDescriptors, GetEnvironmentPrograms()),
		  m_Exposure(m_Device, m_PhysicalDevice, m_Timeline, m_TextureDescriptors.GetBindlessLayout(),
			  m_Shaders.Get(ShaderProgram::ExposureHistogram)),
		  m_Lights(m_Device, m_PhysicalDevice, m_Timeline, m_FrameLayout.Get(), m_Shaders.Get(ShaderProgram::LightClusters)),
		  m_Ambient(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(), m_Shaders.Get(ShaderProgram::AmbientTrace),
			  m_Shaders.Get(ShaderProgram::AmbientBlur))
	{
		Log(LogLevel::Info,
			std::string("Selected GPU: ") +
			m_PhysicalDevice.Properties.deviceName);

		Log(LogLevel::Info,
			"Vulkan " + std::to_string(VK_API_VERSION_MAJOR(m_PhysicalDevice.Properties.apiVersion)) + "." +
			std::to_string(VK_API_VERSION_MINOR(m_PhysicalDevice.Properties.apiVersion)) +
			" device; M3 features: descriptor indexing " + (m_PhysicalDevice.DescriptorIndexing ? "yes" : "no") +
			", draw indirect count " + (m_PhysicalDevice.DrawIndirectCount ? "yes" : "no"));

		Log(LogLevel::Info,
			"Queue families: graphics=" +
			std::to_string(m_PhysicalDevice.QueueFamilies.Graphics.value()) +
			", present=" +
			std::to_string(m_PhysicalDevice.QueueFamilies.Present.value()));

		const std::array<std::byte, 4> white{ std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255} };
		m_WhiteTexture = &CreateTexture({ 1, 1, white, TextureColorSpace::Linear });
		// Materials without a texture name bindless element 0 (G4).
		if (m_WhiteTexture->GetBindlessIndex() != 0)
			throw std::logic_error("The white texture must be bindless element 0");
		PrepareSwapchain();
		Log(LogLevel::Info, "Vulkan renderer context created");
	}

	bool VulkanContext::Impl::PrepareSwapchain()
	{
		const auto framebuffer = m_Window.GetFramebufferState();
		if (!framebuffer.IsDrawable())
			return false;
		if (m_Swapchain.has_value())
		{
			if (m_FramebufferRevision == framebuffer.Revision)
				return m_Renderer.has_value();
			ResetSwapchain();
		}

		m_Swapchain.emplace(m_Device, m_PhysicalDevice, m_Surface.Get(), framebuffer, m_Config.Present);
		if (m_Swapchain->Get() == VK_NULL_HANDLE)
		{
			m_Swapchain.reset();
			return false;
		}
		try
		{
			const VulkanFrameRenderer::Shaders shaders{ GetLitShaders(),
				m_Shaders.Get(ShaderProgram::SpriteVertex), m_Shaders.Get(ShaderProgram::SpriteFragment),
				m_Shaders.Get(ShaderProgram::DebugLineVertex), m_Shaders.Get(ShaderProgram::DebugLineFragment),
				m_Shaders.Get(ShaderProgram::OverlayVertex), m_Shaders.Get(ShaderProgram::OverlayFragment),
				m_Shaders.Get(ShaderProgram::ToneMapVertex), m_Shaders.Get(ShaderProgram::ToneMapFragment),
				m_Shaders.Get(ShaderProgram::TemporalFragment), m_Shaders.Get(ShaderProgram::SmaaEdgesFragment),
				m_Shaders.Get(ShaderProgram::SmaaWeightsFragment), m_Shaders.Get(ShaderProgram::SmaaBlendFragment),
				m_Shaders.Get(ShaderProgram::SkyFragment) };
			m_Renderer.emplace(m_Device, m_PhysicalDevice, *m_Swapchain, m_PhysicalDevice.QueueFamilies.Graphics.value(),
				m_TextureDescriptors, m_FrameLayout.Get(), m_GpuScene, m_DepthRange, m_Environment, m_Exposure, m_Lights, m_Ambient,
				shaders,
				m_Timeline,
				m_ShadowSettings.Resolution, GetAntiAliasingSetup(),
				m_RetainedPipelines ? &*m_RetainedPipelines : nullptr);
			m_RetainedPipelines.reset();
		}
		catch (...)
		{
			m_Swapchain.reset();
			throw;
		}
		m_FramebufferRevision = framebuffer.Revision;

		const auto extent = m_Swapchain->GetExtent();
		Log(LogLevel::Info,
			"Swapchain created: " + std::to_string(extent.width) + " x " +
			std::to_string(extent.height) + ", images=" +
			std::to_string(m_Swapchain->GetImages().size()) + ", format=" +
			std::to_string(m_Swapchain->GetFormat()) + ", present=" + PresentModeName(m_Swapchain->GetPresentMode()));
		// The frame trace's gpu_pass_<n>_ns columns follow this order (docs/VisualQualityDesign.md, T2).
		std::string passes;
		for (const auto& pass : m_Renderer->GetPassNames())
			passes += (passes.empty() ? "" : ", ") + pass;
		Log(LogLevel::Info, "Render graph passes: " + passes);
		return true;
	}

	namespace
	{
		bool IsLitProgram(ShaderProgram program)
		{
			return GetReloadGroup(program) == ShaderReloadGroup::Lit;
		}

		std::string ProgramNames(const std::vector<ShaderLibrary::Candidate>& candidates)
		{
			std::string names;
			for (const auto& candidate : candidates)
				names += (names.empty() ? "" : ", ") + std::string(ShaderLibrary::GetSourceName(candidate.Program));
			return names;
		}

		// The changed inputs behind a group of compiles, for example "Material.hlsli".
		std::string Triggers(const std::vector<ShaderLibrary::Candidate>& candidates)
		{
			std::vector<std::string> names;
			for (const auto& candidate : candidates)
				for (const auto& name : candidate.Trigger)
					if (std::find(names.begin(), names.end(), name) == names.end())
						names.push_back(name);
			std::string text;
			for (const auto& name : names)
				text += (text.empty() ? "" : ", ") + name;
			return text.empty() ? "-" : text;
		}

		double MaxCompile(const std::vector<ShaderLibrary::Candidate>& candidates)
		{
			double result = 0.0;
			for (const auto& candidate : candidates)
				result = std::max(result, candidate.CompileMs);
			return result;
		}

		// Replaces queued entries for the same program; the newest compile wins.
		void Merge(std::vector<ShaderLibrary::Candidate>& queue, std::vector<ShaderLibrary::Candidate> candidates)
		{
			for (auto& candidate : candidates)
			{
				std::erase_if(queue, [&](const ShaderLibrary::Candidate& queued) { return queued.Program == candidate.Program; });
				queue.push_back(std::move(candidate));
			}
		}

		std::span<const std::uint32_t> WordsOf(const ShaderLibrary& library,
			const std::vector<ShaderLibrary::Candidate>& candidates, ShaderProgram program)
		{
			for (const auto& candidate : candidates)
				if (candidate.Program == program)
					return candidate.Words;
			return library.Get(program);
		}

		// Developer debug lines (FD-32 collider view): DebugLineVertex in, the frame uniform at set 0.
		ShaderInterface DebugLineVertexInterface()
		{
			ShaderInterface result;
			result.Inputs = { { 0, 3 }, { 1, 4 } };
			result.Outputs = { { 0, 4 } };
			result.Buffers.push_back({ 0, 0, 0, FrameOffsets() });
			return result;
		}

		// The output pass's full-screen triangle: no vertex input (docs/VisualQualityDesign.md, T4).
		ShaderInterface ToneMapVertexInterface()
		{
			return {};
		}

		// The output pass: the HDR image through the bindless array, two push-constant words.
		ShaderInterface ToneMapFragmentInterface()
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, 4 } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			using Constants = VulkanToneMapPipeline::Constants;
			result.PushConstantOffsets = { offsetof(Constants, Input), offsetof(Constants, EncodeSrgb), offsetof(Constants, Curve),
				offsetof(Constants, Table), offsetof(Constants, Balance), offsetof(Constants, Saturation),
				offsetof(Constants, Padding) };
			return result;
		}

		// Temporal anti-aliasing's resolve (V-C): render-graph images through the bindless array and samplers.
		ShaderInterface TemporalFragmentInterface()
		{
			using Constants = VulkanFrameRenderer::TemporalConstants;
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, 4 } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			result.PushConstantOffsets = { offsetof(Constants, Reprojection), offsetof(Constants, Color),
				offsetof(Constants, Motion), offsetof(Constants, Depth), offsetof(Constants, History),
				offsetof(Constants, Reset), offsetof(Constants, Width), offsetof(Constants, Height),
				offsetof(Constants, Feedback), offsetof(Constants, JitterX), offsetof(Constants, Padding) };
			return result;
		}

		// The sky's passes (V4): images through the bindless array and samplers, one output of the given width.
		ShaderInterface EnvironmentFragmentInterface(std::vector<std::uint32_t> constants, std::uint32_t components)
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, components } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			result.PushConstantOffsets = std::move(constants);
			return result;
		}

		// SMAA's passes (T18): render-graph images and SMAA's textures through the bindless array, one output of
		// the given width.
		ShaderInterface SmaaFragmentInterface(std::uint32_t components)
		{
			using Constants = VulkanFrameRenderer::SmaaConstants;
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, components } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			result.PushConstantOffsets = { offsetof(Constants, Metrics), offsetof(Constants, Color), offsetof(Constants, Edges),
				offsetof(Constants, Weights), offsetof(Constants, Area), offsetof(Constants, Search),
				offsetof(Constants, DecodeSrgb), offsetof(Constants, Padding) };
			return result;
		}

		// The shared 2D path: OverlayQuad instances in, no descriptor buffers (docs/UIDesign.md, section 4).
		ShaderInterface OverlayVertexInterface()
		{
			ShaderInterface result;
			result.Inputs = { { 0, 4 }, { 1, 4 }, { 2, 4 }, { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 2, true } };
			result.Outputs = { { 0, 2 }, { 1, 2 }, { 2, 2 }, { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 4 }, { 7, 2, true } };
			// The push constant is the framebuffer size.
			result.PushConstantOffsets = { 0 };
			return result;
		}

		ShaderInterface SpriteFragmentInterface()
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Inputs = SpriteStageVariables();
			result.Outputs = { { 0, 4 }, { 1, 2 } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			return result;
		}

		void CheckProgram(ShaderProgram program, std::span<const std::uint32_t> words)
		{
			switch (program)
			{
			case ShaderProgram::LitVertex:
				CheckShaderInterface(words, LitVertexInterface());
				break;
			case ShaderProgram::SpriteVertex:
				CheckShaderInterface(words, SpriteVertexInterface());
				break;
			case ShaderProgram::SpriteFragment:
				CheckShaderInterface(words, SpriteFragmentInterface());
				break;
			case ShaderProgram::Scatter:
				CheckShaderInterface(words, VulkanGpuScene::GetScatterInterface());
				break;
			case ShaderProgram::Cull:
				CheckShaderInterface(words, VulkanGpuScene::GetCullInterface());
				break;
			case ShaderProgram::DebugLineVertex:
				CheckShaderInterface(words, DebugLineVertexInterface());
				break;
			case ShaderProgram::DebugLineFragment:
				// Its only input is the color the vertex stage writes. Not checked: pipeline creation does
				// not validate stage interfaces, and validation layers only log a mismatch.
				break;
			case ShaderProgram::OverlayVertex:
				CheckShaderInterface(words, OverlayVertexInterface());
				break;
			case ShaderProgram::OverlayFragment:
				// It reads what the vertex stage writes and the bindless array. Not checked: pipeline
				// creation does not validate stage interfaces, and validation layers only log a mismatch.
				break;
			case ShaderProgram::ToneMapVertex:
				CheckShaderInterface(words, ToneMapVertexInterface());
				break;
			case ShaderProgram::ToneMapFragment:
				CheckShaderInterface(words, ToneMapFragmentInterface());
				break;
			case ShaderProgram::LitFragment:
			case ShaderProgram::UnlitFragment:
			case ShaderProgram::NormalsFragment:
			case ShaderProgram::WireframeFragment:
				// Every lit view's fragment shader uses the material interface.
				CheckShaderInterface(words, LitFragmentInterface());
				break;
			case ShaderProgram::ShadowVertex:
				CheckShaderInterface(words, ShadowVertexInterface());
				break;
			case ShaderProgram::ShadowFragment:
				CheckShaderInterface(words, ShadowFragmentInterface());
				break;
			case ShaderProgram::TemporalFragment:
				CheckShaderInterface(words, TemporalFragmentInterface());
				break;
			case ShaderProgram::EnvironmentSkyFragment:
			case ShaderProgram::EnvironmentSpecularFragment:
			case ShaderProgram::EnvironmentDiffuseFragment:
				CheckShaderInterface(words, EnvironmentFragmentInterface({ 0, 16, 32, 48, 64 }, 4));
				break;
			case ShaderProgram::EnvironmentTableFragment:
				CheckShaderInterface(words, EnvironmentFragmentInterface({ 0, 8, 12 }, 2));
				break;
			case ShaderProgram::SkyFragment:
			{
				using Constants = VulkanFrameRenderer::SkyConstants;
				auto sky = EnvironmentFragmentInterface({ offsetof(Constants, ClipToDirection), offsetof(Constants, Source),
					offsetof(Constants, Rotation), offsetof(Constants, Sun), offsetof(Constants, SunColor) }, 4);
				sky.Outputs.push_back({ 1, 2 });
				// The frame uniform, for the fog toward the sky (V7).
				sky.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
				CheckShaderInterface(words, sky);
				break;
			}
			case ShaderProgram::SmaaEdgesFragment:
				CheckShaderInterface(words, SmaaFragmentInterface(2));
				break;
			case ShaderProgram::SmaaWeightsFragment:
			case ShaderProgram::SmaaBlendFragment:
				CheckShaderInterface(words, SmaaFragmentInterface(4));
				break;
			case ShaderProgram::DepthRange:
				CheckShaderInterface(words, VulkanDepthRange::GetInterface());
				break;
			case ShaderProgram::ExposureHistogram:
				CheckShaderInterface(words, VulkanExposure::GetInterface());
				break;
			case ShaderProgram::LightClusters:
				CheckShaderInterface(words, VulkanLights::GetInterface());
				break;
			case ShaderProgram::AmbientTrace:
				CheckShaderInterface(words, VulkanAmbientOcclusion::GetTraceInterface());
				break;
			case ShaderProgram::AmbientBlur:
				CheckShaderInterface(words, VulkanAmbientOcclusion::GetBlurInterface());
				break;
			default:
				// A new program needs its own check and group here and in ApplyShaderReloads. This runs on
				// the reload worker, which reports the failed import; nothing is published.
				throw std::logic_error("unclassified shader program");
			}
		}
	}

	VulkanEnvironment::Programs VulkanContext::Impl::GetEnvironmentPrograms(const std::vector<ShaderLibrary::Candidate>* candidates)
	{
		static const std::vector<ShaderLibrary::Candidate> none;
		const auto& list = candidates ? *candidates : none;
		return { WordsOf(m_Shaders, list, ShaderProgram::ToneMapVertex),
			WordsOf(m_Shaders, list, ShaderProgram::EnvironmentSkyFragment),
			WordsOf(m_Shaders, list, ShaderProgram::EnvironmentSpecularFragment),
			WordsOf(m_Shaders, list, ShaderProgram::EnvironmentDiffuseFragment),
			WordsOf(m_Shaders, list, ShaderProgram::EnvironmentTableFragment) };
	}

	VulkanFrameRenderer::LitShaders VulkanContext::Impl::GetLitShaders() const
	{
		return { m_Shaders.Get(ShaderProgram::LitVertex), m_Shaders.Get(ShaderProgram::LitFragment),
			m_Shaders.Get(ShaderProgram::UnlitFragment), m_Shaders.Get(ShaderProgram::NormalsFragment),
			m_Shaders.Get(ShaderProgram::WireframeFragment), m_Shaders.Get(ShaderProgram::ShadowVertex),
			m_Shaders.Get(ShaderProgram::ShadowFragment) };
	}

	void VulkanContext::Impl::ApplyShaderReloads()
	{
		if (!m_Shaders.IsWatching())
			return;
		// Candidates arrive only once every program has settled, so a header edit's dependents
		// publish in the same frame and a vertex/fragment pair never mixes versions (H2).
		std::vector<ShaderLibrary::Candidate> sprites;
		std::vector<ShaderLibrary::Candidate> compute;
		std::vector<ShaderLibrary::Candidate> debugLines;
		std::vector<ShaderLibrary::Candidate> overlay;
		std::vector<ShaderLibrary::Candidate> toneMap;
		std::vector<ShaderLibrary::Candidate> depthRange;
		std::vector<ShaderLibrary::Candidate> ambient;
		std::vector<ShaderLibrary::Candidate> lit;
		for (auto& candidate : m_Shaders.TakeReady())
		{
			// The group comes from the program table (ShaderLibrary.cpp), which classifies every program.
			switch (GetReloadGroup(candidate.Program))
			{
			case ShaderReloadGroup::Lit: lit.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Sprite: sprites.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Scene: compute.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::DebugLine: debugLines.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Overlay: overlay.push_back(std::move(candidate)); break;
			// Every full-screen pipeline draws with ToneMapVertex's triangle, so they publish together.
			case ShaderReloadGroup::FullScreen: toneMap.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Measurement: depthRange.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::AmbientOcclusion: ambient.push_back(std::move(candidate)); break;
			default: throw std::logic_error("A shader program has an unknown reload group");
			}
		}
		const auto publish = [&](const char* group, std::vector<ShaderLibrary::Candidate>& candidates,
			const std::function<void()>& replace)
		{
			if (candidates.empty())
				return;
			try
			{
				const auto start = std::chrono::steady_clock::now();
				replace();
				const std::chrono::duration<double, std::milli> pipelines = std::chrono::steady_clock::now() - start;
				m_ShaderReports.push_back({ group, ProgramNames(candidates), Triggers(candidates), MaxCompile(candidates),
					pipelines.count() });
				for (auto& candidate : candidates)
					m_Shaders.Set(candidate.Program, std::move(candidate.Words), pipelines);
			}
			catch (const std::exception& error)
			{
				Log(LogLevel::Warning, std::string("Cannot replace ") + group + " pipelines for " +
					ProgramNames(candidates) + ": " + error.what());
			}
		};
		publish("Sprite", sprites, [&]
		{
			m_Renderer->ReplaceSpritePipelines(WordsOf(m_Shaders, sprites, ShaderProgram::SpriteVertex),
				WordsOf(m_Shaders, sprites, ShaderProgram::SpriteFragment));
		});
		publish("GPU scene", compute, [&]
		{
			m_GpuScene.ReplacePipelines(WordsOf(m_Shaders, compute, ShaderProgram::Scatter),
				WordsOf(m_Shaders, compute, ShaderProgram::Cull));
		});
		publish("Debug line", debugLines, [&]
		{
			m_Renderer->ReplaceDebugLinePipeline(WordsOf(m_Shaders, debugLines, ShaderProgram::DebugLineVertex),
				WordsOf(m_Shaders, debugLines, ShaderProgram::DebugLineFragment));
		});
		publish("Overlay", overlay, [&]
		{
			m_Renderer->ReplaceOverlayPipeline(WordsOf(m_Shaders, overlay, ShaderProgram::OverlayVertex),
				WordsOf(m_Shaders, overlay, ShaderProgram::OverlayFragment));
		});
		publish("Full-screen", toneMap, [&]
		{
			m_Renderer->ReplaceToneMapPipeline(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapFragment));
			m_Renderer->ReplaceTemporalPipeline(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::TemporalFragment));
			m_Renderer->ReplaceSmaaPipelines(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SmaaEdgesFragment),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SmaaWeightsFragment),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SmaaBlendFragment));
			m_Renderer->ReplaceSkyPipeline(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SkyFragment));
			// Replacing the environment's pipelines re-bakes the sky maps, so only their own programs do.
			const bool environment = std::any_of(toneMap.begin(), toneMap.end(), [](const ShaderLibrary::Candidate& candidate)
			{
				const auto program = candidate.Program;
				return program == ShaderProgram::ToneMapVertex || program == ShaderProgram::EnvironmentSkyFragment ||
					program == ShaderProgram::EnvironmentSpecularFragment ||
					program == ShaderProgram::EnvironmentDiffuseFragment || program == ShaderProgram::EnvironmentTableFragment;
			});
			if (environment)
				m_Environment.ReplacePipelines(GetEnvironmentPrograms(&toneMap));
		});
		publish("Measurement", depthRange, [&]
		{
			m_DepthRange.ReplacePipeline(WordsOf(m_Shaders, depthRange, ShaderProgram::DepthRange));
			m_Exposure.ReplacePipeline(WordsOf(m_Shaders, depthRange, ShaderProgram::ExposureHistogram));
			m_Lights.ReplacePipeline(WordsOf(m_Shaders, depthRange, ShaderProgram::LightClusters));
		});
		publish("Ambient occlusion", ambient, [&]
		{
			m_Ambient.ReplacePipelines(WordsOf(m_Shaders, ambient, ShaderProgram::AmbientTrace),
				WordsOf(m_Shaders, ambient, ShaderProgram::AmbientBlur));
		});
		Merge(m_LitQueued, std::move(lit));
		UpdateLitBuild();
	}

	void VulkanContext::Impl::UpdateLitBuild()
	{
		try
		{
			if (m_LitBuild)
			{
				if (m_LitBuild->Result.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
					return;
				auto build = std::move(*m_LitBuild);
				m_LitBuild.reset();
				auto result = build.Result.get();
				if (m_LitQueued.empty() && m_Renderer->IsCurrent(build.Factory))
				{
					m_Renderer->UseLitPipelines(std::move(result.Pipelines));
					m_ShaderReports.push_back({ "Lit", ProgramNames(build.Shaders), Triggers(build.Shaders),
						MaxCompile(build.Shaders), result.BuildMs });
					for (const auto& candidate : build.Shaders)
						if (candidate.Program == ShaderProgram::LitVertex)
							++m_LitVertexGeneration;
					for (auto& candidate : build.Shaders)
						m_Shaders.Set(candidate.Program, std::move(candidate.Words),
							std::chrono::duration<double, std::milli>(result.BuildMs));
				}
				else
				{
					// Newer shaders or new attachment formats: rebuild with everything still unpublished.
					auto newer = std::move(m_LitQueued);
					m_LitQueued = std::move(build.Shaders);
					Merge(m_LitQueued, std::move(newer));
				}
			}
			if (m_LitQueued.empty())
				return;
			auto shaders = std::make_shared<std::vector<ShaderLibrary::Candidate>>(std::move(m_LitQueued));
			m_LitQueued.clear();
			// The worker reads its own copy of every lit program's words.
			auto words = std::make_shared<std::array<std::vector<std::uint32_t>, 7>>();
			const std::array programs{ ShaderProgram::LitVertex, ShaderProgram::LitFragment, ShaderProgram::UnlitFragment,
				ShaderProgram::NormalsFragment, ShaderProgram::WireframeFragment, ShaderProgram::ShadowVertex,
				ShaderProgram::ShadowFragment };
			for (std::size_t index = 0; index < programs.size(); ++index)
			{
				const auto source = WordsOf(m_Shaders, *shaders, programs[index]);
				(*words)[index].assign(source.begin(), source.end());
			}
			const auto factory = m_Renderer->GetLitPipelineFactory();
			auto result = std::async(std::launch::async, [factory, words]
			{
				const auto start = std::chrono::steady_clock::now();
				auto pipelines = factory.Create({ (*words)[0], (*words)[1], (*words)[2], (*words)[3], (*words)[4],
					(*words)[5], (*words)[6] });
				const std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
				return LitPipelineResult{ std::move(pipelines), time.count() };
			});
			m_LitBuild.emplace(LitPipelineBuild{ std::move(*shaders), factory, std::move(result) });
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Warning, std::string("Cannot replace lit pipelines: ") + error.what());
		}
	}

	void VulkanContext::Impl::UpdateMaterialPipelines()
	{
		if (m_MaterialPipelines.empty() || !m_Renderer)
			return;
		const auto factory = m_Renderer->GetLitPipelineFactory();
		const auto vertex = m_Shaders.Get(ShaderProgram::LitVertex);
		std::vector<std::shared_ptr<const VulkanColorPipeline>> published;
		std::vector<std::shared_ptr<const VulkanColorPipeline>> shadows;
		std::vector<std::shared_ptr<const VulkanColorPipeline>> depths;
		published.reserve(m_MaterialPipelines.size());
		shadows.reserve(m_MaterialPipelines.size());
		depths.reserve(m_MaterialPipelines.size());
		for (auto& entry : m_MaterialPipelines)
		{
			// Only materials on the engine's vertex program follow its reloads.
			const bool current = entry.Attempted && entry.BuiltRevision == entry.Revision &&
				(!entry.VertexWords.empty() || entry.BuiltVertex == m_LitVertexGeneration) &&
				entry.BuiltColor == factory.GetColorFormat();
			if (!current)
			{
				entry.Attempted = true;
				entry.BuiltRevision = entry.Revision;
				entry.BuiltVertex = m_LitVertexGeneration;
				entry.BuiltColor = factory.GetColorFormat();
				try
				{
					const auto start = std::chrono::steady_clock::now();
					auto pipeline = factory.CreateMaterial(entry.VertexWords.empty() ? vertex
						: std::span<const std::uint32_t>(entry.VertexWords), entry.Words);
					std::shared_ptr<const VulkanColorPipeline> shadow;
					std::shared_ptr<const VulkanColorPipeline> depth;
					if (!entry.VertexWords.empty())
					{
						shadow = factory.CreateMaterialShadow(entry.VertexWords);
						depth = factory.CreateMaterialDepth(entry.VertexWords);
					}
					const std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
					// Submitted frames may still draw with the previous pipelines (R3).
					if (entry.Pipeline)
						m_Timeline.Retire(std::move(entry.Pipeline));
					if (entry.Shadow)
						m_Timeline.Retire(std::move(entry.Shadow));
					if (entry.Depth)
						m_Timeline.Retire(std::move(entry.Depth));
					entry.Pipeline = std::move(pipeline);
					entry.Shadow = std::move(shadow);
					entry.Depth = std::move(depth);
					Log(LogLevel::Info, "Material shader pipeline built: " + entry.Shader.ToString() + " in " +
						std::to_string(time.count()) + " ms");
				}
				catch (const std::exception& error)
				{
					// The last good pipeline keeps drawing; a new shader draws with the engine's lit pipeline.
					Log(LogLevel::Warning, "Cannot build the pipeline of material shader " + entry.Shader.ToString() +
						"; it draws with " + (entry.Pipeline ? "its last good version" : "the engine's lit shader") + ": " +
						error.what());
				}
			}
			published.push_back(entry.Pipeline);
			shadows.push_back(entry.Shadow);
			depths.push_back(entry.Depth);
		}
		m_Renderer->SetMaterialPipelines(std::move(published), std::move(shadows), std::move(depths));
	}

	void VulkanContext::Impl::ResetSwapchain()
	{
		CheckVulkanResult(vkDeviceWaitIdle(m_Device.Get()), "vkDeviceWaitIdle (swapchain recreation)");
		if (m_Renderer)
			m_RetainedPipelines = m_Renderer->GetPipelines();
		m_Renderer.reset();
		m_Swapchain.reset();
		m_Timeline.Collect();
	}

	std::size_t VulkanContext::Impl::CreateMeshSlot(std::span<const ColorVertex> vertices,
		std::span<const std::uint32_t> indices, bool managed)
	{
		const auto index = ReserveResourceSlot(m_Meshes);
		// The copies go into the frame's upload batch (FD-22).
		auto owner = std::make_shared<VulkanMesh>(m_MeshPool, m_Uploads, vertices, indices);
		auto& slot = m_Meshes[index];
		slot.Owner = std::move(owner);
		++slot.Generation;
		slot.Alive = true;
		slot.Managed = managed;
		return index;
	}

	const VulkanTexture& VulkanContext::Impl::CreateTexture(const TextureDesc& description)
	{
		return *m_Textures[CreateTextureSlot(description, false)].Owner;
	}

	std::size_t VulkanContext::Impl::CreateTextureSlot(const TextureDesc& description, bool managed, TextureUse use)
	{
		CollectResources();
		const auto index = ReserveResourceSlot(m_Textures);
		// Content gets mip maps (FD-21); engine textures such as glyph pages are updated in place and
		// keep one level.
		auto texture = std::make_shared<VulkanTexture>(m_Device, m_PhysicalDevice, description, m_Uploads,
			use == TextureUse::Content);
		// The batch references the image until the GPU has run it.
		m_Uploads.Keep(texture);
		m_TextureDescriptors.CreateBinding(*texture, use);
		auto& slot = m_Textures[index];
		slot.Owner = std::move(texture);
		++slot.Generation;
		slot.Alive = true;
		slot.Managed = managed;
		return index;
	}

	void VulkanContext::Impl::CollectResources() noexcept
	{
		// A released texture's slot keeps its owner until the retirement queue drops its copy.
		m_Timeline.Collect();
		for (auto& slot : m_Textures)
			if (!slot.Alive && slot.Owner && slot.Owner.use_count() == 1)
			{
				m_TextureDescriptors.ReleaseBinding(*slot.Owner);
				slot.Owner.reset();
			}
	}

	std::optional<VulkanContext::RenderedCameraView> VulkanContext::Impl::DrawFrameWithView(
		const CameraViewBuilder& buildView, RenderWorld* world, const VulkanGpuScene::MeshResolver& resolveMesh,
		const SceneLighting& lighting, std::span<const DebugLineVertex> debugLines, const OverlayFrame& overlay)
	{
		const auto frameStart = std::chrono::steady_clock::now();
		auto* metrics = GetFrameMetrics();
		FrameSection preparation(metrics ? &metrics->RenderPrepare : nullptr);
		CollectResources();
		if (!PrepareSwapchain() || !buildView)
			return std::nullopt;

		const auto extent = m_Swapchain->GetExtent();
		const auto cameraView = buildView(extent.width, extent.height);
		if (!cameraView)
			return std::nullopt;

		ApplyShaderReloads();
		const Mat4& view = cameraView->View;
		const Mat4 viewProjection = cameraView->Projection * view;

		// Visibility and ordering complete before acquisition or command recording.
		// Shader time (B0 contract 1): the renderer's own clock, so material effects run in any play state.
		const auto now = std::chrono::steady_clock::now();
		const float seconds = std::chrono::duration<float>(now - m_ClockStart).count();
		const float delta = m_LastFrame ? std::chrono::duration<float>(now - *m_LastFrame).count() : 0.0f;
		m_LastFrame = now;
		// Automatic exposure (V5): the camera eases toward what the latest measured frame calls for, most of the way
		// in its adaptation time, within its limits and offset by its compensation.
		auto exposed = lighting;
		if (exposed.Look.AutoExposure)
		{
			const auto& look = exposed.Look;
			const auto measured = m_Renderer->TakeMeasuredEv100();
			if (!m_AdaptedEv100)
				m_AdaptedEv100 = std::clamp(measured.value_or(lighting.ExposureEv100), look.MinEv100, look.MaxEv100);
			else if (measured)
			{
				const float target = std::clamp(*measured, look.MinEv100, look.MaxEv100);
				const float blend = look.AdaptationSeconds > 0.0f ? 1.0f - std::exp(-delta / look.AdaptationSeconds) : 1.0f;
				*m_AdaptedEv100 += (target - *m_AdaptedEv100) * blend;
			}
			exposed.ExposureEv100 = std::clamp(*m_AdaptedEv100 - look.Compensation, -16.0f, 32.0f);
		}
		else
			m_AdaptedEv100.reset();
		// The cascades fit the depth range of the last frame whose reduction was read (T8).
		const auto drawn = m_Renderer->GetDrawnDepthRange();
		// Temporal anti-aliasing (V-C): eight jitter positions from the Halton (2, 3) sequence, centred on the
		// pixel, and the camera as the previous frame drew it.
		VulkanTemporalView temporal;
		const auto halton = [](std::uint32_t index, std::uint32_t base)
		{
			float fraction = 1.0f;
			float result = 0.0f;
			for (; index > 0; index /= base)
			{
				fraction /= static_cast<float>(base);
				result += fraction * static_cast<float>(index % base);
			}
			return result;
		};
		temporal.Width = extent.width;
		temporal.Height = extent.height;
		// Without anti-aliasing there is no jitter and every frame starts without history.
		if (m_Config.Smoothing == AntiAliasing::Temporal)
		{
			const auto step = static_cast<std::uint32_t>(m_TemporalFrame++ % 8) + 1;
			temporal.JitterX = halton(step, 2) - 0.5f;
			temporal.JitterY = halton(step, 3) - 0.5f;
			temporal.Previous = m_PreviousViewProjection;
		}
		BuildVulkanDrawQueue(m_DrawQueue, view, cameraView->Projection, exposed, m_ShadowSettings,
			m_PhysicalDevice.DepthClamp, drawn ? std::optional<ShadowFit>(ShadowFit{ drawn->Nearest, drawn->Farthest }) :
			std::nullopt, temporal, seconds, delta);
		m_PreviousViewProjection = m_DrawQueue.UnjitteredViewProjection;
		m_DrawQueue.DebugLines = debugLines;
		m_DrawQueue.Overlay = overlay.Quads;
		// Resolved by the public DrawFrame, which may read texture handles.
		m_DrawQueue.Uploads.swap(m_ResolvedUploads);
		m_ResolvedUploads.clear();
		// Lit meshes and sprites: plan the GPU scene's upload; culling happens on the GPU (G5), and the
		// blended sprites are sorted here (B0 contract 4).
		m_GpuScene.Plan(world ? &world->GetState() : nullptr, resolveMesh, m_MeshRevision, view, viewProjection);
		if (metrics)
		{
			// Indirect commands and the blended draw; the wireframe view draws the mesh commands twice.
			const auto meshes = m_GpuScene.GetDrawCount() - m_GpuScene.GetSpriteCommandCount();
			metrics->DrawCalls = meshes * (m_View == RenderView::Wireframe ? 2 : 1) + m_GpuScene.GetSpriteCommandCount() +
				(m_GpuScene.GetBlendedCount() != 0 ? 1 : 0);
		}
		preparation.End();
		UpdateMaterialPipelines();
		// The batch goes first on the queue, so this frame samples what it filled.
		m_Uploads.Submit();
		if (!m_Renderer->Draw(*m_Swapchain,
			m_Device.GetGraphicsQueue(), m_Device.GetPresentQueue(),
			m_DrawQueue, m_MeshPool, m_TextureDescriptors.GetBindlessSet(), metrics, m_View))
		{
			ResetSwapchain();
			return std::nullopt;
		}
		if (metrics)
		{
			metrics->Presented = TraceNanoseconds(TraceClock::now().time_since_epoch());
			// Upload batches that completed since the last frame, and the device memory in use (measurement 6).
			metrics->UploadGpu = m_Uploads.TakeGpuNanoseconds();
			metrics->GpuMemory = m_Device.GetMemory().GetStats().AllocatedBytes;
		}
		if (!m_HasPresentedFrame)
		{
			Log(LogLevel::Info, "First Vulkan frame presented");
			m_HasPresentedFrame = true;
		}
		// One line per published group: the H7 summary, with the presentation clock for timing.
		const auto present = std::chrono::steady_clock::now();
		const std::chrono::duration<double, std::milli> frameWork = present - frameStart;
		for (const auto& report : m_ShaderReports)
			Log(LogLevel::Info, std::format(
				"{} shader reload presented: {}; trigger {}; compile {:.3f} ms, pipelines {:.3f} ms, frame {:.3f} ms, clock {} ns",
				report.Group, report.Programs, report.Trigger, report.CompileMs, report.PipelineMs, frameWork.count(),
				std::chrono::duration_cast<std::chrono::nanoseconds>(present.time_since_epoch()).count()));
		m_ShaderReports.clear();
		return RenderedCameraView{ *cameraView, extent.width, extent.height };
	}

	VulkanContext::Impl::~Impl()
	{
		m_LitBuild.reset();
		const VkResult result = vkDeviceWaitIdle(m_Device.Get());
		if (result != VK_SUCCESS)
		{
			Log(LogLevel::Error,
				"vkDeviceWaitIdle failed during shutdown: " +
				std::to_string(result));
		}
	}

	VulkanContext::VulkanContext(const Window& window)
		: VulkanContext(window, RendererConfig{})
	{
	}

	VulkanContext::VulkanContext(const Window& window, const RendererConfig& config)
		: m_Impl(std::make_unique<Impl>(window, config))
	{
		// The sprite quad (B0 contract 4): an XZ quad facing -Y, which sprites place by size and pivot.
		// Images are top-row first, so V=0 is the top edge. It lives as long as the context.
		const std::array<ColorVertex, 4> vertices
		{
			ColorVertex{ { -0.5f, 0.0f, -0.5f }, { 1.0f, 1.0f, 1.0f }, { 0.0f, -1.0f, 0.0f }, { 0.0f, 1.0f } },
			ColorVertex{ { 0.5f, 0.0f, -0.5f }, { 1.0f, 1.0f, 1.0f }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 1.0f } },
			ColorVertex{ { 0.5f, 0.0f, 0.5f }, { 1.0f, 1.0f, 1.0f }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f } },
			ColorVertex{ { -0.5f, 0.0f, 0.5f }, { 1.0f, 1.0f, 1.0f }, { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f } }
		};
		const std::array<std::uint32_t, 6> indices{ 0, 1, 2, 2, 3, 0 };
		const auto index = m_Impl->CreateMeshSlot(vertices, indices, false);
		m_Impl->m_SpriteMesh = MeshHandle(m_Impl->m_MeshContextId, index, m_Impl->m_Meshes[index].Generation);
	}

	MeshHandle VulkanContext::GetSpriteMesh() const noexcept
	{
		return m_Impl->m_SpriteMesh;
	}

	VulkanContext::~VulkanContext() = default;

	bool VulkanContext::PrepareSwapchain()
	{
		return m_Impl->PrepareSwapchain();
	}

	const VulkanMesh* VulkanContext::ResolveMesh(MeshHandle mesh) const noexcept
	{
		if (mesh.m_Context != m_Impl->m_MeshContextId || mesh.m_Index >= m_Impl->m_Meshes.size())
			return nullptr;
		const auto& slot = m_Impl->m_Meshes[static_cast<std::size_t>(mesh.m_Index)];
		return slot.Alive && slot.Generation == mesh.m_Generation ? slot.Owner.get() : nullptr;
	}

	MeshHandle VulkanContext::CreateManagedMesh(std::span<const ColorVertex> vertices,
		std::span<const std::uint32_t> indices)
	{
		const auto index = m_Impl->CreateMeshSlot(vertices, indices, true);
		return MeshHandle(m_Impl->m_MeshContextId, index, m_Impl->m_Meshes[index].Generation);
	}

	TextureHandle VulkanContext::CreateManagedTexture(const TextureDesc& description, TextureUse use)
	{
		const auto index = m_Impl->CreateTextureSlot(description, true, use);
		return TextureHandle(m_Impl->m_MeshContextId, index, m_Impl->m_Textures[index].Generation);
	}

	const VulkanTexture* VulkanContext::ResolveTexture(TextureHandle texture) const noexcept
	{
		if (texture.m_Context != m_Impl->m_MeshContextId || texture.m_Index >= m_Impl->m_Textures.size())
			return nullptr;
		const auto& slot = m_Impl->m_Textures[static_cast<std::size_t>(texture.m_Index)];
		return slot.Alive && slot.Generation == texture.m_Generation ? slot.Owner.get() : nullptr;
	}

	bool VulkanContext::ReleaseMesh(MeshHandle mesh) noexcept
	{
		if (!ResolveMesh(mesh))
			return false;
		auto& slot = m_Impl->m_Meshes[static_cast<std::size_t>(mesh.m_Index)];
		if (!slot.Managed)
			return false;
		slot.Alive = false;
		++m_Impl->m_MeshRevision;
		// Submitted frames may still read the mesh buffers (R3).
		m_Impl->m_Timeline.Retire(std::move(slot.Owner));
		return true;
	}

	bool VulkanContext::ReleaseTexture(TextureHandle texture) noexcept
	{
		if (!ResolveTexture(texture))
			return false;
		auto& slot = m_Impl->m_Textures[static_cast<std::size_t>(texture.m_Index)];
		if (!slot.Managed)
			return false;
		slot.Alive = false;
		// Submitted frames may still sample the image; the slot is freed once this copy drops (R3).
		m_Impl->m_Timeline.Retire(slot.Owner);
		m_Impl->CollectResources();
		return true;
	}

	void VulkanContext::CollectResources() noexcept
	{
		m_Impl->CollectResources();
	}

	bool VulkanContext::SwapMeshContents(MeshHandle left, MeshHandle right) noexcept
	{
		if (!ResolveMesh(left) || !ResolveMesh(right))
			return false;
		auto& a = m_Impl->m_Meshes[static_cast<std::size_t>(left.m_Index)];
		auto& b = m_Impl->m_Meshes[static_cast<std::size_t>(right.m_Index)];
		if (!a.Managed || !b.Managed)
			return false;
		a.Owner->SwapData(*b.Owner);
		++m_Impl->m_MeshRevision;
		return true;
	}

	std::uint32_t VulkanContext::UseMaterialShader(AssetId shader, std::span<const std::uint32_t> words, std::uint64_t revision,
		std::span<const std::uint32_t> vertexWords)
	{
		auto& pipelines = m_Impl->m_MaterialPipelines;
		auto found = std::find_if(pipelines.begin(), pipelines.end(),
			[&](const Impl::MaterialPipeline& entry) { return entry.Shader == shader; });
		if (found == pipelines.end())
		{
			pipelines.push_back({ shader, revision, std::vector<std::uint32_t>(words.begin(), words.end()),
				std::vector<std::uint32_t>(vertexWords.begin(), vertexWords.end()) });
			return static_cast<std::uint32_t>(pipelines.size());
		}
		if (found->Revision != revision)
		{
			found->Revision = revision;
			found->Words.assign(words.begin(), words.end());
			found->VertexWords.assign(vertexWords.begin(), vertexWords.end());
		}
		return static_cast<std::uint32_t>(found - pipelines.begin()) + 1;
	}

	bool VulkanContext::SwapTextureContents(TextureHandle left, TextureHandle right) noexcept
	{
		if (!ResolveTexture(left) || !ResolveTexture(right))
			return false;
		auto& a = m_Impl->m_Textures[static_cast<std::size_t>(left.m_Index)];
		auto& b = m_Impl->m_Textures[static_cast<std::size_t>(right.m_Index)];
		if (!a.Managed || !b.Managed)
			return false;
		// Frames already submitted may sample the element being rewritten; without the old per-upload
		// fence wait, wait for them here: a rare one-frame stall in development (B0 contract 5).
		try
		{
			m_Impl->m_Timeline.Wait(m_Impl->m_Timeline.GetNextValue() - 1);
		}
		catch (...)
		{
			return false;
		}
		a.Owner->SwapImage(*b.Owner);
		m_Impl->m_TextureDescriptors.WriteBinding(*a.Owner, *a.Owner);
		m_Impl->m_TextureDescriptors.WriteBinding(*b.Owner, *b.Owner);
		return true;
	}

	VulkanResourceStats VulkanContext::GetResourceStats() const noexcept
	{
		VulkanResourceStats result;
		result.MeshSlots = m_Impl->m_Meshes.size();
		result.TextureSlots = m_Impl->m_Textures.size();
		for (const auto& slot : m_Impl->m_Meshes)
			if (slot.Alive)
			{
				++result.Meshes;
				result.ManagedMeshes += slot.Managed;
			}
		for (const auto& slot : m_Impl->m_Textures)
			if (slot.Alive)
			{
				++result.Textures;
				result.ManagedTextures += slot.Managed;
			}
			else if (slot.Owner)
				++result.RetiredTextures;
		result.BindlessEngine = m_Impl->m_TextureDescriptors.GetEngineElements();
		result.BindlessContent = m_Impl->m_TextureDescriptors.GetContentElements();
		const auto memory = m_Impl->m_Device.GetMemory().GetStats();
		result.GpuAllocations = memory.Allocations;
		result.GpuAllocatedBytes = static_cast<std::size_t>(memory.AllocatedBytes);
		result.GpuBlockBytes = static_cast<std::size_t>(memory.BlockBytes);
		return result;
	}

	void VulkanContext::WatchShaders()
	{
		m_Impl->m_Shaders.Watch(CheckProgram);
	}

	bool VulkanContext::IsRenderViewAvailable(RenderView view) const noexcept
	{
		return view != RenderView::Wireframe || m_Impl->m_PhysicalDevice.FillModeNonSolid;
	}

	bool VulkanContext::SetRenderView(RenderView view)
	{
		if (!IsRenderViewAvailable(view))
			return false;
		m_Impl->m_View = view;
		return true;
	}

	RenderView VulkanContext::GetRenderView() const noexcept
	{
		return m_Impl->m_View;
	}

	std::optional<VulkanContext::RenderedCameraView> VulkanContext::DrawFrame(
		const CameraViewBuilder& buildView, RenderWorld* world, const SceneLighting& lighting,
		std::span<const DebugLineVertex> debugLines, const OverlayFrame& overlay)
	{
		// Handle resolution belongs to the context, which MeshHandle befriends.
		const VulkanGpuScene::MeshResolver resolveMesh = [this](MeshHandle handle) -> const VulkanMeshData*
		{
			const auto* mesh = ResolveMesh(handle);
			return mesh ? mesh->GetData().get() : nullptr;
		};
		m_Impl->m_ResolvedUploads.clear();
		for (const auto& upload : overlay.Uploads)
		{
			const auto* texture = ResolveTexture(upload.Texture);
			const auto extent = texture ? texture->GetExtent() : VkExtent2D{};
			if (!texture || upload.Width == 0 || upload.Height == 0 || upload.X + upload.Width > extent.width ||
				upload.Y + upload.Height > extent.height ||
				upload.Pixels.size() != std::size_t{ upload.Width } * upload.Height * 4)
				throw std::invalid_argument("Overlay texture upload does not fit its texture");
			m_Impl->m_ResolvedUploads.push_back({ texture->GetImage(), upload.X, upload.Y, upload.Width, upload.Height,
				upload.Pixels });
		}
		return m_Impl->DrawFrameWithView(buildView, world, resolveMesh, lighting, debugLines, overlay);
	}

	std::uint32_t VulkanContext::GetBindlessIndex(TextureHandle texture) const noexcept
	{
		const auto* resolved = ResolveTexture(texture);
		return resolved ? resolved->GetBindlessIndex() : 0;
	}

	std::pair<std::uint32_t, std::uint32_t> VulkanContext::GetDrawableSize() const noexcept
	{
		if (!m_Impl->m_Swapchain)
			return { 0, 0 };
		const auto extent = m_Impl->m_Swapchain->GetExtent();
		return { extent.width, extent.height };
	}
}
