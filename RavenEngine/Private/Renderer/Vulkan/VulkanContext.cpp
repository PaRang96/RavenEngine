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
#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/FrameTrace.hpp"
#include "Renderer/Vulkan/VulkanDrawQueue.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"
#include "Renderer/Vulkan/VulkanSkinning.hpp"
#include "Renderer/Vulkan/VulkanDepthRange.hpp"
#include "Renderer/Vulkan/VulkanSmaaTextures.hpp"
#include "Renderer/Vulkan/VulkanEnvironment.hpp"
#include "Renderer/Vulkan/VulkanExposure.hpp"
#include "Renderer/Vulkan/VulkanLights.hpp"
#include "Renderer/QualityTiers.hpp"
#include "Renderer/RenderScale.hpp"
#include "Renderer/RenderWorldState.hpp"

#include "Raven/Core/Log.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/Platform/Window.hpp"
#include "Raven/Renderer/CameraView.hpp"
#include "Raven/Renderer/LightUnits.hpp"
#include "Platform/PlatformCapabilities.hpp"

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

	namespace
	{
		// The radical inverse of index in base: the Halton sequence's value at index, in [0, 1).
		float Halton(std::uint32_t index, std::uint32_t base) noexcept
		{
			float fraction = 1.0f;
			float result = 0.0f;
			for (; index > 0; index /= base)
			{
				fraction /= static_cast<float>(base);
				result += fraction * static_cast<float>(index % base);
			}
			return result;
		}

		bool SameSize(VkExtent2D left, VkExtent2D right) noexcept
		{
			return left.width == right.width && left.height == right.height;
		}

		// The render scale setting, for log lines.
		std::string DescribeRenderScale(float setting)
		{
			return setting == GraphicsSettings::AutomaticRenderScale ? std::string("automatic") : std::format("{}", setting);
		}

		// Why the automatic scale is where it is, for log lines.
		std::string DescribeRenderScaleReason(const RenderScaleController& controller)
		{
			const auto change = controller.GetLastChange();
			if (!change)
				return controller.GetTargetInterval() > 0.0 ?
					std::format("start, target {:.2f} ms", controller.GetTargetInterval() * 1000.0) : std::string("start, no target");
			switch (change->Cause)
			{
			case RenderScaleCause::Missed: return std::format("missed {:.1f}% of refreshes", change->MissedShare * 100.0);
			case RenderScaleCause::Probe: return "probe";
			case RenderScaleCause::ProbeFailed: return std::format("probe failed, held {:.0f} s", change->HoldSeconds);
			}
			throw std::logic_error("Unknown render scale cause");
		}
	}

	struct VulkanContext::Impl
	{
		Impl(const Window& window, const RendererConfig& config);
		~Impl();

		bool PrepareSwapchain();
		// The view rectangle cut to the swapchain's extent; the whole extent without one.
		VkRect2D GetSceneArea() const noexcept;
		// The size the scene is rendered at in an area of that size, from the render scale setting and the automatic step.
		VkExtent2D GetRenderExtent(VkExtent2D area) const noexcept;
		void ResetSwapchain();
		// Drops the frame renderer, keeping the swapchain; the next PrepareSwapchain builds it again (V10).
		void ResetRenderer();
		void BuildRenderer(const VkRect2D& area);
		// Changes the frame renderer's sizes in place. False when that failed: the renderer is gone, to be built again.
		bool ResizeRenderer(const VkRect2D& area);
		// Starts the automatic scale again when something it was measured under changed; true when it did.
		bool UpdateRenderScale(VkExtent2D area);
		// Puts the automatic scale at its start for the area. A targetInterval of 0 keeps it there.
		void StartRenderScale(VkExtent2D area, double targetInterval) noexcept;
		void LogRenderScale() const;
		void UseGraphics(const GraphicsSettings& settings);
		// After a failed build of changed settings: back to m_FallbackGraphics, once. False when there is nothing to go
		// back to: the settings built before, or the failed ones are the fallback itself.
		bool RevertGraphics(const char* reason);
		void ApplyShaderReloads();
		// Builds one reload group's pipelines, swaps them in together and records its programs.
		void PublishShaderGroup(const char* group, std::vector<ShaderLibrary::Candidate>& candidates,
			const std::function<void(VulkanPipelineSwaps&)>& replace);
		void UpdateLitBuild();
		VulkanFrameRenderer::LitShaders GetLitShaders() const;
		void CollectResources() noexcept;
		std::size_t CreateMeshSlot(std::span<const ColorVertex> vertices,
			std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin, const MeshLods& lods, bool managed);
		std::size_t CreateTextureSlot(const TextureDesc& description, bool managed, TextureUse use = TextureUse::Engine);
		const VulkanTexture& CreateTexture(const TextureDesc& description);

		std::optional<RenderedCameraView> DrawFrameWithView(const CameraViewBuilder& buildView,
			RenderWorld* world, const VulkanGpuScene::MeshResolver& resolveMesh, const SceneLighting& lighting = {},
			const DebugLineSet& debugLines = {}, const OverlayFrame& overlay = {});
		// The steps of DrawFrameWithView (docs/CodingRules.md, rule 7).
		float AdaptExposure(const SceneLook& look, float exposure, float delta);
		VulkanTemporalView NextTemporalView(VkExtent2D renderExtent, bool cut);
		void PlanScene(RenderWorld* world, const VulkanGpuScene::MeshResolver& resolveMesh, const Mat4& view,
			const Mat4& viewProjection, FrameMetrics* metrics);
		void ReportShaderReloads(std::chrono::steady_clock::time_point frameStart);
		// Shows the automatic scale the time since the previous frame; the next PrepareSwapchain resizes to a new step.
		void StepRenderScale(double frameSeconds);

		const std::uint64_t m_MeshContextId = AllocateMeshContextId();
		const Window& m_Window;
		// The graphics settings change at runtime (V10); the rest is fixed.
		RendererConfig m_Config;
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
		// What the quality tier draws (docs/VisualQualityDesign.md, T15, V10).
		QualityTier m_Tier = GetQualityTier(m_Config.Graphics.Quality, m_Config);
		// SMAA's precomputed textures, uploaded once when SMAA is chosen (T18).
		const VulkanTexture* m_SmaaArea = nullptr;
		const VulkanTexture* m_SmaaSearch = nullptr;
		VulkanFrameRenderer::AntiAliasingSetup GetAntiAliasingSetup()
		{
			VulkanFrameRenderer::AntiAliasingSetup setup;
			setup.Mode = m_Config.Graphics.Smoothing;
			if (setup.Mode == AntiAliasing::Smaa)
			{
				// Each on its own: a failure between them falls back (RevertGraphics), and choosing SMAA again goes on here.
				if (!m_SmaaArea)
				{
					const auto area = GetSmaaAreaTexture();
					m_SmaaArea = &CreateTexture({ area.Width, area.Height, area.Pixels, TextureColorSpace::Linear });
				}
				if (!m_SmaaSearch)
				{
					const auto search = GetSmaaSearchTexture();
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
		ShadowFitHold m_ShadowFit;
		// GPU-driven lit meshes (docs/GpuDrivenDesign.md, G2/G5); the pass borrows it.
		VulkanGpuScene m_GpuScene;
		// The characters' skinned vertices (docs/SkeletalAnimationDesign.md, A3).
		VulkanSkinning m_Skinning;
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
		// Bloom's chain (V8).
		VulkanBloom m_Bloom;
		// Outlines' spreading step (V8).
		VulkanOutlines m_Outlines;
		// The voxel copy of the scene (docs/GlobalIlluminationDesign.md, G1), kept across renderer rebuilds.
		VulkanVoxels m_Voxels;
		// The probe grids GI lights from (G2), traced through the voxel copy.
		VulkanProbes m_Probes;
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
		// The view rectangle asked for, and the one the frame renderer was built with.
		std::optional<VulkanContext::ViewRect> m_ViewRect;
		VkRect2D m_SceneArea{};
		// The size the frame renderer renders the scene at, before the tone map scales it to m_SceneArea.
		VkExtent2D m_RenderExtent{};
		// The automatic render scale, and what it was started for: a change of any of these makes its measurements void.
		struct RenderScaleInputs
		{
			RenderSize Area;
			GraphicsQuality Quality = GraphicsQuality::High;
			AntiAliasing Smoothing = AntiAliasing::Temporal;
			float Setting = GraphicsSettings::AutomaticRenderScale;
			PresentMode Present = PresentMode::Fifo;
			double RefreshRate = 0.0;

			friend bool operator==(const RenderScaleInputs&, const RenderScaleInputs&) = default;
		};
		RenderScaleController m_RenderScale;
		std::optional<RenderScaleInputs> m_RenderScaleInputs;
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
		// A material shader's pipelines, built on any thread, and the attachment format they draw to.
		struct MaterialBuild
		{
			VulkanFrameRenderer::ShadedPipelines Pipelines;
			std::shared_ptr<const VulkanColorPipeline> Shadow;
			std::shared_ptr<const VulkanColorPipeline> Depth;
			std::shared_ptr<const VulkanColorPipeline> Outline;
			VkFormat Color = VK_FORMAT_UNDEFINED;
			double BuildMs = 0.0;
		};
		// fragment's pipelines on vertex; a material with its own vertex program (ownVertex) also gets its shadow
		// caster, depth prepass and outline pipelines, the last with outline.
		static MaterialBuild BuildMaterial(const VulkanFrameRenderer::LitPipelineFactory& factory,
			std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment, bool ownVertex,
			std::span<const std::uint32_t> outline);
		// Material shader pipelines by key minus one (B0 contract 7).
		struct MaterialPipeline
		{
			AssetId Shader;
			std::uint64_t Revision = 0;
			std::vector<std::uint32_t> Words;
			// The material's vertex program when it moves vertices; empty for the engine's.
			std::vector<std::uint32_t> VertexWords;
			// Its shaded pipelines, one per variant (GI G8); all null until one builds.
			VulkanFrameRenderer::ShadedPipelines Pipelines;
			// Its shadow caster when it moves vertices (docs/VisualQualityDesign.md, T8).
			std::shared_ptr<const VulkanColorPipeline> Shadow;
			std::shared_ptr<const VulkanColorPipeline> Depth;
			// Its outline pipeline when it moves vertices (V8).
			std::shared_ptr<const VulkanColorPipeline> Outline;
			// The attachment format those pipelines draw to; they are drawn with only while it is the renderer's.
			VkFormat PipelineColor = VK_FORMAT_UNDEFINED;
			// A rebuild on a worker while the pipelines above keep drawing, so a reload does not stall a frame (GI G8).
			std::future<MaterialBuild> Pending;
			// What the pipeline was last built from, or is being built from; a difference rebuilds it.
			std::uint64_t BuiltRevision = 0;
			std::uint64_t BuiltVertex = 0;
			std::uint64_t BuiltOutline = 0;
			VkFormat BuiltColor = VK_FORMAT_UNDEFINED;
			bool Attempted = false;
		};
		std::vector<MaterialPipeline> m_MaterialPipelines;
		// Changes whenever the lit vertex shader is replaced, which every material pipeline uses.
		std::uint64_t m_LitVertexGeneration = 1;
		// Changes whenever the outline program is replaced, which materials that move vertices outline with (V8).
		std::uint64_t m_OutlineGeneration = 1;
		void UpdateMaterialPipelines();
		// Replaces entry's pipelines with build's, retiring the old ones.
		void PublishMaterial(MaterialPipeline& entry, MaterialBuild build);
		// Pipelines kept across swapchain recreation while attachment formats match (R2).
		std::optional<VulkanFrameRenderer::Pipelines> m_RetainedPipelines;
		// The settings before a change that has not been built yet (RevertGraphics).
		std::optional<GraphicsSettings> m_FallbackGraphics;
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
		  m_MeshPool(m_Device, m_PhysicalDevice.Properties.limits.maxStorageBufferRange),
		  m_TextureDescriptors(m_Device, m_PhysicalDevice.MaxAnisotropy),
		  m_FrameLayout(m_Device),
		  m_Timeline(m_Device),
		  m_Uploads(m_Device, m_PhysicalDevice, m_Timeline),
		  m_GpuScene(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(),
			  { m_Shaders.Get(ShaderProgram::Scatter), m_Shaders.Get(ShaderProgram::Place), m_Shaders.Get(ShaderProgram::Cull),
				  m_Shaders.Get(ShaderProgram::CullLate), m_Shaders.Get(ShaderProgram::DepthPyramid) }),
		  m_Skinning(m_Device, m_Timeline, m_MeshPool, m_Shaders.Get(ShaderProgram::Skinning)),
		  m_DepthRange(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(),
			  m_Shaders.Get(ShaderProgram::DepthRange)),
		  m_Environment(m_Device, m_Timeline, m_TextureDescriptors, GetEnvironmentPrograms()),
		  m_Exposure(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(),
			  m_Shaders.Get(ShaderProgram::ExposureHistogram)),
		  m_Lights(m_Device, m_Timeline, m_FrameLayout.Get(), m_Shaders.Get(ShaderProgram::LightClusters)),
		  m_Ambient(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(), m_Shaders.Get(ShaderProgram::AmbientTrace),
			  m_Shaders.Get(ShaderProgram::AmbientBlur)),
		  m_Bloom(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(), m_Shaders.Get(ShaderProgram::BloomDown),
			  m_Shaders.Get(ShaderProgram::BloomUp)),
		  m_Outlines(m_Device, m_Timeline, m_TextureDescriptors.GetBindlessLayout(), m_Shaders.Get(ShaderProgram::OutlineEdges)),
		  m_Voxels(m_Device, m_Timeline, m_PhysicalDevice.Has(VulkanFeature::FragmentStoresAndAtomics),
			  m_TextureDescriptors.GetBindlessLayout(), m_FrameLayout.Get(), m_GpuScene.GetLayout(), { m_Shaders.Get(ShaderProgram::VoxelizeVertex),
			  m_Shaders.Get(ShaderProgram::VoxelizeFragment), m_Shaders.Get(ShaderProgram::ToneMapVertex),
			  m_Shaders.Get(ShaderProgram::VoxelViewFragment) }),
		  m_Probes(m_Device, m_Timeline, m_TextureDescriptors, m_Voxels.IsAvailable(), m_FrameLayout.Get(), m_Voxels.GetLayout(),
			  { m_Shaders.Get(ShaderProgram::ProbeTrace), m_Shaders.Get(ShaderProgram::ProbeBlend),
			  m_Shaders.Get(ShaderProgram::ToneMapVertex), m_Shaders.Get(ShaderProgram::ProbeViewFragment),
			  m_Shaders.Get(ShaderProgram::ProbeLight), m_Shaders.Get(ShaderProgram::Reflections),
			  m_Shaders.Get(ShaderProgram::ScreenProbes), m_Shaders.Get(ShaderProgram::ScreenProbeFilter) })
	{
		Log(LogLevel::Info, std::string("Selected GPU: ") + m_PhysicalDevice.Properties.deviceName +
			(m_PhysicalDevice.Driver.empty() ? "" : " (" + m_PhysicalDevice.Driver + ")"));

		Log(LogLevel::Info,
			"Vulkan " + std::to_string(VK_API_VERSION_MAJOR(m_PhysicalDevice.Properties.apiVersion)) + "." +
			std::to_string(VK_API_VERSION_MINOR(m_PhysicalDevice.Properties.apiVersion)) +
			" device");

		if (m_Config.ScreenProbeTile && !RendererConfig::IsScreenProbeTile(*m_Config.ScreenProbeTile))
			Log(LogLevel::Warning, "ScreenProbeTile " + std::to_string(*m_Config.ScreenProbeTile) + " is not a multiple of " +
				std::to_string(RendererConfig::ScreenProbeTileStep) + " from " + std::to_string(RendererConfig::MinScreenProbeTile) +
				" to " + std::to_string(RendererConfig::MaxScreenProbeTile) + ", or 0; the quality tier's is used");
		if (m_PhysicalDevice.PortabilitySubset)
		{
			std::string gaps;
			for (const auto& gap : m_PhysicalDevice.PortabilityGaps)
				gaps += (gaps.empty() ? "" : ", ") + gap;
			Log(LogLevel::Info, gaps.empty() ? std::string("Portability subset: every feature is supported")
				: "Portability subset lacks: " + gaps);
		}
		// F7 skips the view (IsRenderViewAvailable); the line says why.
		if (!m_PhysicalDevice.Has(VulkanFeature::FillModeNonSolid))
			Log(LogLevel::Info, "Wireframe view unavailable: the device lacks fillModeNonSolid");
		if (!m_Voxels.IsAvailable())
			Log(LogLevel::Info, "Voxel copy, probes and their views unavailable: the device lacks fragmentStoresAndAtomics");
		if (constexpr auto bindless = BindlessTextureCapacity + BindlessSamplerCount;
			m_PhysicalDevice.MaxPerSetDescriptors < bindless)
			Log(LogLevel::Info, "The bindless set's " + std::to_string(bindless) + " descriptors exceed this driver's " +
				"guaranteed " + std::to_string(m_PhysicalDevice.MaxPerSetDescriptors) + " per set; it creates the set " +
				"anyway, and the validation layer reports it as one known error (docs/MacOSBuild.md, Vulkan drivers)");

		Log(LogLevel::Info,
			"Queue families: graphics=" +
			std::to_string(m_PhysicalDevice.QueueFamilies.Graphics.value()) +
			", present=" +
			std::to_string(m_PhysicalDevice.QueueFamilies.Present.value()));

		if (m_Config.Graphics.RenderScale == GraphicsSettings::AutomaticRenderScale && !Platform::Capabilities.AutomaticRenderScale)
			Log(LogLevel::Info, "Render scale: automatic is not enabled on this platform; rendering every pixel");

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
		if (m_Swapchain.has_value() && m_FramebufferRevision != framebuffer.Revision)
			ResetSwapchain();
		const bool created = !m_Swapchain.has_value();
		if (created)
		{
			m_Swapchain.emplace(m_Device, m_PhysicalDevice, m_Surface.Get(), framebuffer, m_Config.Present);
			if (m_Swapchain->Get() == VK_NULL_HANDLE)
			{
				m_Swapchain.reset();
				return false;
			}
		}
		// A changed quality tier or anti-aliasing drops only the frame renderer (V10); a changed view rectangle or render
		// scale keeps it and resizes its images.
		const auto area = GetSceneArea();
		const bool areaChanged = !SameSize(area.extent, m_SceneArea.extent) || area.offset.x != m_SceneArea.offset.x ||
			area.offset.y != m_SceneArea.offset.y;
		const bool scaleStarted = UpdateRenderScale(area.extent);
		const bool keep = !created && m_Renderer.has_value();
		if (keep && !areaChanged && SameSize(GetRenderExtent(area.extent), m_RenderExtent))
		{
			// A new render scale that gives the same size needs nothing built.
			m_FallbackGraphics.reset();
			if (scaleStarted)
				LogRenderScale();
			return true;
		}
		// The cascades' span follows the new size from scratch, as after a cut: it narrows only by whole steps, so one
		// widened for another size would stay wider and move every shadow's texels. A resized or new renderer has no
		// depth ranges from before.
		m_ShadowFit.Reset();
		const bool resized = keep && ResizeRenderer(area);
		if (!resized)
		{
			try
			{
				BuildRenderer(area);
			}
			catch (...)
			{
				m_Swapchain.reset();
				throw;
			}
		}
		m_FramebufferRevision = framebuffer.Revision;
		if (m_ViewRect && areaChanged)
			Log(LogLevel::Info, std::format("View rectangle: {} x {} at {}, {}", area.extent.width, area.extent.height,
				area.offset.x, area.offset.y));
		m_SceneArea = area;
		// Asked again, because a failed build may have gone back to other settings.
		const auto renderExtent = GetRenderExtent(area.extent);
		const bool renderResized = !SameSize(renderExtent, m_RenderExtent);
		m_RenderExtent = renderExtent;
		// The first frames after a rebuild say nothing about the scene's cost, whatever caused it.
		m_RenderScale.SettleAfterResize();
		if (scaleStarted || renderResized)
			LogRenderScale();
		if (resized)
			return true;

		const auto extent = m_Swapchain->GetExtent();
		if (created)
			Log(LogLevel::Info, "Swapchain created: " + std::to_string(extent.width) + " x " + std::to_string(extent.height) +
				", images=" + std::to_string(m_Swapchain->GetImages().size()) + ", format=" +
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
			m_Shaders.Get(ShaderProgram::ShadowFragment), m_Shaders.Get(ShaderProgram::OutlineFragment),
			m_Shaders.Get(ShaderProgram::LodsFragment) };
	}

	void VulkanContext::Impl::PublishShaderGroup(const char* group, std::vector<ShaderLibrary::Candidate>& candidates,
		const std::function<void(VulkanPipelineSwaps&)>& replace)
	{
		if (candidates.empty())
			return;
		// A group builds every pipeline first and swaps them in together, so a failure part-way through
		// leaves the whole group on its last good version (H7). An owner that builds all of a group's
		// pipelines in one call replaces them directly.
		try
		{
			const auto start = std::chrono::steady_clock::now();
			VulkanPipelineSwaps swaps;
			replace(swaps);
			swaps.Commit();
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
		std::vector<ShaderLibrary::Candidate> bloom;
		std::vector<ShaderLibrary::Candidate> outlines;
		std::vector<ShaderLibrary::Candidate> voxels;
		std::vector<ShaderLibrary::Candidate> probes;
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
			case ShaderReloadGroup::Bloom: bloom.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Outline: outlines.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Voxels: voxels.push_back(std::move(candidate)); break;
			case ShaderReloadGroup::Probes: probes.push_back(std::move(candidate)); break;
			default: throw std::logic_error("A shader program has an unknown reload group");
			}
		}
		const auto publish = [this](const char* group, std::vector<ShaderLibrary::Candidate>& candidates,
			const std::function<void(VulkanPipelineSwaps&)>& replace) { PublishShaderGroup(group, candidates, replace); };
		publish("Sprite", sprites, [&](VulkanPipelineSwaps&)
		{
			m_Renderer->ReplaceSpritePipelines(WordsOf(m_Shaders, sprites, ShaderProgram::SpriteVertex),
				WordsOf(m_Shaders, sprites, ShaderProgram::SpriteFragment));
		});
		publish("GPU scene", compute, [&](VulkanPipelineSwaps& swaps)
		{
			m_Skinning.PreparePipeline(WordsOf(m_Shaders, compute, ShaderProgram::Skinning), swaps);
			m_GpuScene.ReplacePipelines({ WordsOf(m_Shaders, compute, ShaderProgram::Scatter),
				WordsOf(m_Shaders, compute, ShaderProgram::Place), WordsOf(m_Shaders, compute, ShaderProgram::Cull),
				WordsOf(m_Shaders, compute, ShaderProgram::CullLate), WordsOf(m_Shaders, compute, ShaderProgram::DepthPyramid) });
		});
		publish("Debug line", debugLines, [&](VulkanPipelineSwaps&)
		{
			m_Renderer->ReplaceDebugLinePipeline(WordsOf(m_Shaders, debugLines, ShaderProgram::DebugLineVertex),
				WordsOf(m_Shaders, debugLines, ShaderProgram::DebugLineFragment));
		});
		publish("Overlay", overlay, [&](VulkanPipelineSwaps&)
		{
			m_Renderer->ReplaceOverlayPipeline(WordsOf(m_Shaders, overlay, ShaderProgram::OverlayVertex),
				WordsOf(m_Shaders, overlay, ShaderProgram::OverlayFragment));
		});
		publish("Full-screen", toneMap, [&](VulkanPipelineSwaps& swaps)
		{
			m_Renderer->PrepareToneMapPipeline(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapFragment), swaps);
			m_Renderer->PrepareTemporalPipeline(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::TemporalFragment), swaps);
			m_Renderer->PrepareSmaaPipelines(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SmaaEdgesFragment),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SmaaWeightsFragment),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SmaaBlendFragment), swaps);
			m_Renderer->PrepareSkyPipeline(WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex),
				WordsOf(m_Shaders, toneMap, ShaderProgram::SkyFragment), swaps);
			// Replacing the environment's pipelines re-bakes the sky maps, so only their own programs do.
			const bool environment = std::any_of(toneMap.begin(), toneMap.end(), [](const ShaderLibrary::Candidate& candidate)
			{
				const auto program = candidate.Program;
				return program == ShaderProgram::ToneMapVertex || program == ShaderProgram::EnvironmentSkyFragment ||
					program == ShaderProgram::EnvironmentSpecularFragment ||
					program == ShaderProgram::EnvironmentDiffuseFragment || program == ShaderProgram::EnvironmentTableFragment;
			});
			if (environment)
				m_Environment.PreparePipelines(GetEnvironmentPrograms(&toneMap), swaps);
			// The voxel and probe views draw the same triangle.
			if (std::any_of(toneMap.begin(), toneMap.end(), [](const ShaderLibrary::Candidate& candidate)
				{ return candidate.Program == ShaderProgram::ToneMapVertex; }))
			{
				const auto triangle = WordsOf(m_Shaders, toneMap, ShaderProgram::ToneMapVertex);
				m_Voxels.PreparePipelines({ {}, {}, triangle, {} }, swaps);
				m_Probes.PreparePipelines({ {}, {}, triangle, {} }, swaps);
			}
		});
		publish("Measurement", depthRange, [&](VulkanPipelineSwaps& swaps)
		{
			m_DepthRange.PreparePipeline(WordsOf(m_Shaders, depthRange, ShaderProgram::DepthRange), swaps);
			m_Exposure.PreparePipeline(WordsOf(m_Shaders, depthRange, ShaderProgram::ExposureHistogram), swaps);
			m_Lights.PreparePipeline(WordsOf(m_Shaders, depthRange, ShaderProgram::LightClusters), swaps);
		});
		publish("Ambient occlusion", ambient, [&](VulkanPipelineSwaps&)
		{
			m_Ambient.ReplacePipelines(WordsOf(m_Shaders, ambient, ShaderProgram::AmbientTrace),
				WordsOf(m_Shaders, ambient, ShaderProgram::AmbientBlur));
		});
		publish("Bloom", bloom, [&](VulkanPipelineSwaps&)
		{
			m_Bloom.ReplacePipelines(WordsOf(m_Shaders, bloom, ShaderProgram::BloomDown),
				WordsOf(m_Shaders, bloom, ShaderProgram::BloomUp));
		});
		publish("Outline", outlines, [&](VulkanPipelineSwaps&)
		{
			m_Outlines.ReplacePipeline(WordsOf(m_Shaders, outlines, ShaderProgram::OutlineEdges));
		});
		publish("Voxel", voxels, [&](VulkanPipelineSwaps& swaps)
		{
			m_Voxels.PreparePipelines({ WordsOf(m_Shaders, voxels, ShaderProgram::VoxelizeVertex),
				WordsOf(m_Shaders, voxels, ShaderProgram::VoxelizeFragment), {},
				WordsOf(m_Shaders, voxels, ShaderProgram::VoxelViewFragment) }, swaps);
		});
		publish("Probe", probes, [&](VulkanPipelineSwaps& swaps)
		{
			m_Probes.PreparePipelines({ WordsOf(m_Shaders, probes, ShaderProgram::ProbeTrace),
				WordsOf(m_Shaders, probes, ShaderProgram::ProbeBlend), {},
				WordsOf(m_Shaders, probes, ShaderProgram::ProbeViewFragment),
				WordsOf(m_Shaders, probes, ShaderProgram::ProbeLight),
				WordsOf(m_Shaders, probes, ShaderProgram::Reflections),
				WordsOf(m_Shaders, probes, ShaderProgram::ScreenProbes),
				WordsOf(m_Shaders, probes, ShaderProgram::ScreenProbeFilter) }, swaps);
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
					{
						if (candidate.Program == ShaderProgram::LitVertex)
							++m_LitVertexGeneration;
						if (candidate.Program == ShaderProgram::OutlineFragment)
							++m_OutlineGeneration;
					}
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
			constexpr std::array programs{ ShaderProgram::LitVertex, ShaderProgram::LitFragment, ShaderProgram::UnlitFragment,
				ShaderProgram::NormalsFragment, ShaderProgram::WireframeFragment, ShaderProgram::ShadowVertex,
				ShaderProgram::ShadowFragment, ShaderProgram::OutlineFragment, ShaderProgram::LodsFragment };
			auto words = std::make_shared<std::array<std::vector<std::uint32_t>, programs.size()>>();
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
					(*words)[5], (*words)[6], (*words)[7], (*words)[8] });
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

	VulkanContext::Impl::MaterialBuild VulkanContext::Impl::BuildMaterial(
		const VulkanFrameRenderer::LitPipelineFactory& factory, std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment, bool ownVertex, std::span<const std::uint32_t> outline)
	{
		const auto start = std::chrono::steady_clock::now();
		MaterialBuild build;
		build.Pipelines = factory.CreateMaterial(vertex, fragment);
		if (ownVertex)
		{
			build.Shadow = factory.CreateMaterialShadow(vertex);
			build.Depth = factory.CreateMaterialDepth(vertex);
			build.Outline = factory.CreateMaterialOutline(vertex, outline);
		}
		build.Color = factory.GetColorFormat();
		build.BuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		return build;
	}

	void VulkanContext::Impl::PublishMaterial(MaterialPipeline& entry, MaterialBuild build)
	{
		// Submitted frames may still draw with the previous pipelines (R3).
		for (auto& pipeline : entry.Pipelines)
			if (pipeline)
				m_Timeline.Retire(std::move(pipeline));
		if (entry.Shadow)
			m_Timeline.Retire(std::move(entry.Shadow));
		if (entry.Depth)
			m_Timeline.Retire(std::move(entry.Depth));
		if (entry.Outline)
			m_Timeline.Retire(std::move(entry.Outline));
		entry.Pipelines = std::move(build.Pipelines);
		entry.Shadow = std::move(build.Shadow);
		entry.Depth = std::move(build.Depth);
		entry.Outline = std::move(build.Outline);
		entry.PipelineColor = build.Color;
		Log(LogLevel::Info, "Material shader pipeline built: " + entry.Shader.ToString() + " in " +
			std::to_string(build.BuildMs) + " ms");
	}

	void VulkanContext::Impl::UpdateMaterialPipelines()
	{
		if (m_MaterialPipelines.empty() || !m_Renderer)
			return;
		const auto factory = m_Renderer->GetLitPipelineFactory();
		const auto vertex = m_Shaders.Get(ShaderProgram::LitVertex);
		std::array<VulkanFrameRenderer::MaterialTable, VulkanFrameRenderer::ShadedVariantCount> published;
		VulkanFrameRenderer::MaterialTable shadows;
		VulkanFrameRenderer::MaterialTable depths;
		VulkanFrameRenderer::MaterialTable outlines;
		for (auto& table : published)
			table.reserve(m_MaterialPipelines.size());
		shadows.reserve(m_MaterialPipelines.size());
		depths.reserve(m_MaterialPipelines.size());
		outlines.reserve(m_MaterialPipelines.size());
		const auto outline = m_Shaders.Get(ShaderProgram::OutlineFragment);
		const auto cannotBuild = [](const MaterialPipeline& entry, const std::exception& error)
		{
			// The last good pipeline keeps drawing; a new shader draws with the engine's lit pipeline.
			Log(LogLevel::Warning, "Cannot build the pipeline of material shader " + entry.Shader.ToString() +
				"; it draws with " + (entry.Pipelines.front() ? "its last good version" : "the engine's lit shader") +
				": " + error.what());
		};
		for (auto& entry : m_MaterialPipelines)
		{
			// A rebuild that finished replaces the last good pipelines, even if a newer one is due, since it is newer.
			if (entry.Pending.valid() && entry.Pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
			{
				try
				{
					PublishMaterial(entry, entry.Pending.get());
				}
				catch (const std::exception& error)
				{
					cannotBuild(entry, error);
				}
			}
			// Only materials on the engine's vertex program follow its reloads; only those with their own follow the
			// outline program's, since the others outline with the lit pipelines.
			const bool current = entry.Attempted && entry.BuiltRevision == entry.Revision &&
				(!entry.VertexWords.empty() || entry.BuiltVertex == m_LitVertexGeneration) &&
				(entry.VertexWords.empty() || entry.BuiltOutline == m_OutlineGeneration) &&
				entry.BuiltColor == factory.GetColorFormat();
			if (!current && !entry.Pending.valid())
			{
				entry.Attempted = true;
				entry.BuiltRevision = entry.Revision;
				entry.BuiltVertex = m_LitVertexGeneration;
				entry.BuiltOutline = m_OutlineGeneration;
				entry.BuiltColor = factory.GetColorFormat();
				const bool ownVertex = !entry.VertexWords.empty();
				if (entry.Pipelines.front() && entry.PipelineColor == factory.GetColorFormat())
				{
					// A reload: the worker reads its own copy of the programs; the last good pipelines draw meanwhile.
					auto words = std::make_shared<const std::array<std::vector<std::uint32_t>, 3>>(
						std::array<std::vector<std::uint32_t>, 3>{ ownVertex ? entry.VertexWords :
						std::vector<std::uint32_t>(vertex.begin(), vertex.end()), entry.Words,
						std::vector<std::uint32_t>(outline.begin(), outline.end()) });
					entry.Pending = std::async(std::launch::async, [factory, words, ownVertex]
					{
						return BuildMaterial(factory, (*words)[0], (*words)[1], ownVertex, (*words)[2]);
					});
				}
				else
				{
					// A material's first pipelines, or new attachment formats: built now, so no frame draws it with the
					// engine's lit shader or with pipelines for other attachments.
					try
					{
						PublishMaterial(entry, BuildMaterial(factory, ownVertex ? std::span<const std::uint32_t>(
							entry.VertexWords) : vertex, entry.Words, ownVertex, outline));
					}
					catch (const std::exception& error)
					{
						cannotBuild(entry, error);
					}
				}
			}
			// Pipelines for other attachments are not drawn with: the material falls back to the lit ones.
			const bool usable = entry.PipelineColor == factory.GetColorFormat();
			for (std::size_t variant = 0; variant < published.size(); ++variant)
				published[variant].push_back(usable ? entry.Pipelines[variant] : nullptr);
			shadows.push_back(usable ? entry.Shadow : nullptr);
			depths.push_back(usable ? entry.Depth : nullptr);
			outlines.push_back(usable ? entry.Outline : nullptr);
		}
		m_Renderer->SetMaterialPipelines(std::move(published), std::move(shadows), std::move(depths), std::move(outlines));
	}

	VkRect2D VulkanContext::Impl::GetSceneArea() const noexcept
	{
		const auto extent = m_Swapchain->GetExtent();
		if (!m_ViewRect || m_ViewRect->X >= extent.width || m_ViewRect->Y >= extent.height)
			return { {}, extent };
		const auto& rect = *m_ViewRect;
		return { { static_cast<std::int32_t>(rect.X), static_cast<std::int32_t>(rect.Y) },
			{ std::min(rect.Width, extent.width - rect.X), std::min(rect.Height, extent.height - rect.Y) } };
	}

	VkExtent2D VulkanContext::Impl::GetRenderExtent(VkExtent2D area) const noexcept
	{
		const auto size = SelectRenderSize({ area.width, area.height }, m_Config.Graphics.RenderScale, m_RenderScale.GetStep());
		return { size.Width, size.Height };
	}

	bool VulkanContext::Impl::UpdateRenderScale(VkExtent2D area)
	{
		const auto& graphics = m_Config.Graphics;
		const RenderScaleInputs inputs{ { area.width, area.height }, graphics.Quality, graphics.Smoothing, graphics.RenderScale,
			m_Swapchain->GetPresentMode(), m_Window.GetRefreshRate() };
		if (m_RenderScaleInputs == inputs)
			return false;
		m_RenderScaleInputs = inputs;
		// Only FIFO waits for refreshes, so only there can one be missed.
		const bool adjusts = Platform::Capabilities.AutomaticRenderScale &&
			inputs.Setting == GraphicsSettings::AutomaticRenderScale && inputs.Present == PresentMode::Fifo;
		StartRenderScale(area, adjusts ?
			TargetFrameInterval(inputs.RefreshRate, m_Config.MaxFrameRate, m_Tier.TargetFrameRate) : 0.0);
		return true;
	}

	void VulkanContext::Impl::StartRenderScale(VkExtent2D area, double targetInterval) noexcept
	{
		// Where the platform does not enable it, automatic keeps every pixel.
		m_RenderScale.Reset(Platform::Capabilities.AutomaticRenderScale ?
			StaticRenderScaleStep({ area.width, area.height }) : RenderScaleSteps, targetInterval);
	}

	void VulkanContext::Impl::LogRenderScale() const
	{
		const float setting = m_Config.Graphics.RenderScale;
		const auto source = setting != GraphicsSettings::AutomaticRenderScale ? "fixed " + DescribeRenderScale(setting) :
			"automatic, " + (Platform::Capabilities.AutomaticRenderScale ? DescribeRenderScaleReason(m_RenderScale) :
				std::string("not enabled"));
		Log(LogLevel::Info, std::format("Render scale: {} x {} of {} x {} ({})", m_RenderExtent.width, m_RenderExtent.height,
			m_SceneArea.extent.width, m_SceneArea.extent.height, source));
	}

	bool VulkanContext::Impl::ResizeRenderer(const VkRect2D& area)
	{
		try
		{
			m_Renderer->Resize(*m_Swapchain, area, GetRenderExtent(area.extent));
		}
		catch (const VulkanDeviceLostError&)
		{
			throw;
		}
		catch (const std::runtime_error& error)
		{
			// A driver or memory error, as in BuildRenderer, which can go back to the settings built before.
			Log(LogLevel::Warning, std::string("Cannot resize the scene's images; building the frame renderer again: ") +
				error.what());
			ResetRenderer();
			// A step this GPU cannot make images for is not tried again.
			StartRenderScale(area.extent, 0.0);
			return false;
		}
		m_FallbackGraphics.reset();
		return true;
	}

	void VulkanContext::Impl::ResetSwapchain()
	{
		ResetRenderer();
		m_Swapchain.reset();
	}

	void VulkanContext::Impl::BuildRenderer(const VkRect2D& area)
	{
		const VulkanFrameRenderer::Shaders shaders{ GetLitShaders(),
			m_Shaders.Get(ShaderProgram::SpriteVertex), m_Shaders.Get(ShaderProgram::SpriteFragment),
			m_Shaders.Get(ShaderProgram::DebugLineVertex), m_Shaders.Get(ShaderProgram::DebugLineFragment),
			m_Shaders.Get(ShaderProgram::OverlayVertex), m_Shaders.Get(ShaderProgram::OverlayFragment),
			m_Shaders.Get(ShaderProgram::ToneMapVertex), m_Shaders.Get(ShaderProgram::ToneMapFragment),
			m_Shaders.Get(ShaderProgram::TemporalFragment), m_Shaders.Get(ShaderProgram::SmaaEdgesFragment),
			m_Shaders.Get(ShaderProgram::SmaaWeightsFragment), m_Shaders.Get(ShaderProgram::SmaaBlendFragment),
			m_Shaders.Get(ShaderProgram::SkyFragment) };
		const auto build = [&]
		{
			m_Renderer.emplace(m_Device, m_PhysicalDevice, *m_Swapchain, area, GetRenderExtent(area.extent),
				m_PhysicalDevice.QueueFamilies.Graphics.value(),
				m_TextureDescriptors, m_FrameLayout.Get(), m_GpuScene, m_Skinning, m_DepthRange, m_Environment, m_Exposure, m_Lights, m_Ambient,
				m_Bloom, m_Outlines, m_Voxels, m_Probes, shaders,
				m_Timeline,
				m_Tier, GetAntiAliasingSetup(),
				m_RetainedPipelines ? &*m_RetainedPipelines : nullptr);
		};
		try
		{
			build();
		}
		catch (const VulkanDeviceLostError&)
		{
			throw;
		}
		catch (const std::runtime_error& error)
		{
			// A driver or memory error. Host memory exhaustion (std::bad_alloc) and engine bugs (std::logic_error) stay
			// fatal (docs/DataModelDesign.md, FD-06). No frame uses what the failed build made.
			if (!RevertGraphics(error.what()))
				throw;
			UpdateRenderScale(area.extent);
			build();
		}
		m_RetainedPipelines.reset();
		m_FallbackGraphics.reset();
	}

	void VulkanContext::Impl::UseGraphics(const GraphicsSettings& settings)
	{
		m_Config.Graphics = settings;
		m_Tier = GetQualityTier(settings.Quality, m_Config);
		// A new anti-aliasing mode starts without jitter steps or history.
		m_TemporalFrame = 0;
		m_PreviousViewProjection.reset();
	}

	bool VulkanContext::Impl::RevertGraphics(const char* reason)
	{
		const auto fallback = std::exchange(m_FallbackGraphics, std::nullopt);
		const auto failed = m_Config.Graphics;
		if (!fallback || (fallback->Quality == failed.Quality && fallback->Smoothing == failed.Smoothing &&
			fallback->RenderScale == failed.RenderScale))
			return false;
		UseGraphics(*fallback);
		Log(LogLevel::Warning, std::format("This GPU cannot build graphics quality {} with anti-aliasing {} and render scale {}; "
			"going back to {} with {} and {}: {}", GetQualityName(failed.Quality), GetAntiAliasingName(failed.Smoothing),
			DescribeRenderScale(failed.RenderScale), GetQualityName(fallback->Quality), GetAntiAliasingName(fallback->Smoothing),
			DescribeRenderScale(fallback->RenderScale), reason));
		return true;
	}

	void VulkanContext::Impl::ResetRenderer()
	{
		CheckVulkanResult(vkDeviceWaitIdle(m_Device.Get()), "vkDeviceWaitIdle (frame renderer rebuild)");
		if (m_Renderer)
			m_RetainedPipelines = m_Renderer->GetPipelines();
		m_Renderer.reset();
		m_Timeline.Collect();
	}

	std::size_t VulkanContext::Impl::CreateMeshSlot(std::span<const ColorVertex> vertices,
		std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin, const MeshLods& lods, bool managed)
	{
		const auto index = ReserveResourceSlot(m_Meshes);
		// The copies go into the frame's upload batch (FD-22).
		auto owner = std::make_shared<VulkanMesh>(m_MeshPool, m_Uploads, vertices, indices, skin, lods);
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
		// keep one LOD.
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

	void VulkanContext::Impl::StepRenderScale(double frameSeconds)
	{
		// The interval reaches back to the previous frame's start, so it holds that frame's waits.
		m_RenderScale.Add(frameSeconds, m_Renderer->GetBlockedSeconds());
		if (m_RenderScale.TakeFloorReport())
			Log(LogLevel::Info, "Render scale: at its lowest and still missing refreshes; a lower quality tier is the next step");
	}

	// Automatic exposure (V5): the camera eases toward what the latest measured frame calls for, most of the way in its
	// adaptation time, within its limits and offset by its compensation. Manual exposure passes through.
	float VulkanContext::Impl::AdaptExposure(const SceneLook& look, float exposure, float delta)
	{
		if (!look.AutoExposure)
		{
			m_AdaptedEv100.reset();
			return exposure;
		}
		const auto measured = m_Renderer->TakeMeasuredEv100();
		if (!m_AdaptedEv100)
			m_AdaptedEv100 = std::clamp(measured.value_or(exposure), look.MinEv100, look.MaxEv100);
		else if (measured)
		{
			const float target = std::clamp(*measured, look.MinEv100, look.MaxEv100);
			const float blend = look.AdaptationSeconds > 0.0f ? 1.0f - std::exp(-delta / look.AdaptationSeconds) : 1.0f;
			*m_AdaptedEv100 += (target - *m_AdaptedEv100) * blend;
		}
		return std::clamp(*m_AdaptedEv100 - look.Compensation, LightLimits::MinEv100, LightLimits::MaxEv100);
	}

	// The camera as the previous frame drew it, which temporal anti-aliasing (V-C) and GI's passes that reuse the
	// previous frame (G5, GI-G step 6) read, whatever the anti-aliasing; a camera cut starts without it (V10). Temporal
	// anti-aliasing adds eight jitter positions from the Halton (2, 3) sequence, centred on the pixel, a fraction of a
	// rendered pixel each.
	VulkanTemporalView VulkanContext::Impl::NextTemporalView(VkExtent2D renderExtent, bool cut)
	{
		VulkanTemporalView temporal;
		temporal.Width = renderExtent.width;
		temporal.Height = renderExtent.height;
		if (!cut)
			temporal.Previous = m_PreviousViewProjection;
		if (m_Config.Graphics.Smoothing == AntiAliasing::Temporal)
		{
			const auto step = static_cast<std::uint32_t>(m_TemporalFrame++ % 8) + 1;
			temporal.JitterX = Halton(step, 2) - 0.5f;
			temporal.JitterY = Halton(step, 3) - 0.5f;
		}
		return temporal;
	}

	// Lit meshes and sprites: plan the GPU scene's upload; culling happens on the GPU (G5), and the blended sprites are
	// sorted here (B0 contract 4).
	void VulkanContext::Impl::PlanScene(RenderWorld* world, const VulkanGpuScene::MeshResolver& resolveMesh, const Mat4& view,
		const Mat4& viewProjection, FrameMetrics* metrics)
	{
		// Characters first (docs/SkeletalAnimationDesign.md, A3): the scene draws the vertices their skinning writes, and
		// ranges for new ones may grow the mesh pool through the frame's upload batch.
		auto* state = world ? &world->GetState() : nullptr;
		m_Skinning.Plan(state, resolveMesh, m_Uploads);
		m_GpuScene.Plan(state, resolveMesh, m_MeshRevision, m_Skinning, view, viewProjection);
		// Every plan's changes reach the voxel copy, whether or not this frame fills a level (G1), and the probes near
		// them, which start again or follow faster (G6): all of them after a new world, mesh or material, none when too
		// many objects moved to list (such a scene's light changes everywhere and all the time).
		const auto changes = m_GpuScene.GetChanges();
		m_Voxels.MarkChanges(changes);
		if (changes.Replaced)
			m_Probes.Forget(VulkanProbes::Restart);
		else if (!changes.All)
			for (const auto& box : changes.Bounds)
				m_Probes.Forget(box.Min, box.Max);
		if (metrics)
		{
			// Indirect commands and the blended draw; the wireframe view draws the mesh commands twice, and a frame that
			// culls by occlusion draws the camera's commands once for each of its two lists (docs/CrowdsDesign.md,
			// section 21).
			const auto meshes = m_GpuScene.GetDrawCount() - m_GpuScene.GetSpriteCommandCount();
			const std::uint32_t lists = m_Renderer && m_Renderer->Occludes(m_View) ? 2 : 1;
			metrics->DrawCalls = lists * (meshes * (m_View == RenderView::Wireframe ? 2 : 1) +
				m_GpuScene.GetSpriteCommandCount()) + (m_GpuScene.GetBlendedCount() != 0 ? 1 : 0);
		}
	}

	// One line per published shader group once its first frame is presented: the H7 summary, with the presentation
	// clock for timing.
	void VulkanContext::Impl::ReportShaderReloads(std::chrono::steady_clock::time_point frameStart)
	{
		const auto present = std::chrono::steady_clock::now();
		const std::chrono::duration<double, std::milli> frameWork = present - frameStart;
		for (const auto& report : m_ShaderReports)
			Log(LogLevel::Info, std::format(
				"{} shader reload presented: {}; trigger {}; compile {:.3f} ms, pipelines {:.3f} ms, frame {:.3f} ms, clock {} ns",
				report.Group, report.Programs, report.Trigger, report.CompileMs, report.PipelineMs, frameWork.count(),
				std::chrono::duration_cast<std::chrono::nanoseconds>(present.time_since_epoch()).count()));
		m_ShaderReports.clear();
	}

	std::optional<VulkanContext::RenderedCameraView> VulkanContext::Impl::DrawFrameWithView(
		const CameraViewBuilder& buildView, RenderWorld* world, const VulkanGpuScene::MeshResolver& resolveMesh,
		const SceneLighting& lighting, const DebugLineSet& debugLines, const OverlayFrame& overlay)
	{
		const auto frameStart = std::chrono::steady_clock::now();
		auto* metrics = GetFrameMetrics();
		FrameSection preparation(metrics ? &metrics->RenderPrepare : nullptr);
		CollectResources();
		if (!PrepareSwapchain() || !buildView)
			return std::nullopt;

		const auto extent = m_SceneArea.extent;
		const auto cameraView = buildView(extent.width, extent.height);
		if (!cameraView)
			return std::nullopt;

		ApplyShaderReloads();
		const Mat4& view = cameraView->View;
		const Mat4 viewProjection = cameraView->Projection * view;

		// Shader time (B0 contract 1): the renderer's own clock, so material effects run in any play state.
		const auto now = std::chrono::steady_clock::now();
		const float seconds = std::chrono::duration<float>(now - m_ClockStart).count();
		const float delta = std::chrono::duration<float>(now - std::exchange(m_LastFrame, now).value_or(now)).count();
		StepRenderScale(delta);
		auto exposed = lighting;
		exposed.ExposureEv100 = AdaptExposure(lighting.Look, lighting.ExposureEv100, delta);
		// The cascades fit the depth ranges of the last frames whose reduction was read (T8); after a cut the span starts
		// afresh, from ranges drawn at the new place only.
		if (cameraView->Cut)
		{
			m_ShadowFit.Reset();
			m_Renderer->ForgetDrawnDepth();
		}
		std::optional<ShadowSpan> span;
		if (const auto drawn = m_Renderer->GetDrawnDepthRange())
			span = m_ShadowFit.Follow({ drawn->Nearest, drawn->Farthest }, cameraView->Projection, delta);
		const auto temporal = NextTemporalView(m_RenderExtent, cameraView->Cut);
		BuildVulkanDrawQueue(m_DrawQueue, view, cameraView->Projection, exposed, m_Tier.Sun,
			m_PhysicalDevice.Has(VulkanFeature::DepthClamp),
			span, temporal, seconds, delta);
		m_PreviousViewProjection = m_DrawQueue.UnjitteredViewProjection;
		m_DrawQueue.Sharpening = m_Config.Graphics.Smoothing == AntiAliasing::Temporal ? m_Config.Graphics.Sharpening : 0.0f;
		m_DrawQueue.DebugLines = debugLines.Tested;
		m_DrawQueue.DebugLinesOnTop = debugLines.OnTop;
		m_DrawQueue.Overlay = overlay.Quads;
		// Resolved by the public DrawFrame, which may read texture handles.
		m_DrawQueue.Uploads.swap(m_ResolvedUploads);
		m_ResolvedUploads.clear();
		PlanScene(world, resolveMesh, view, viewProjection, metrics);
		// Who gets a pose of their own next frame follows from this camera (docs/CrowdsDesign.md, CR3).
		if (world)
		{
			const auto& eye = m_DrawQueue.Frame.CameraPosition;
			world->GetState().Skins.View = { { eye.X, eye.Y, eye.Z },
				0.5f * std::abs(cameraView->Projection(1, 1)) * static_cast<float>(m_RenderExtent.height),
				cameraView->Projection(3, 3) == 0.0f, m_Tier.LodError };
		}
		UpdateMaterialPipelines();
		// The batch goes first on the queue, so this frame samples what it filled.
		m_Uploads.Submit();
		// Publishing material pipelines and submitting the upload batch count as preparation, so no frame-thread
		// stretch falls outside every trace column.
		preparation.End();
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
			metrics->RenderWidth = m_RenderExtent.width;
			metrics->RenderHeight = m_RenderExtent.height;
			// Upload batches that completed since the last frame, and the device memory in use (measurement 6).
			metrics->UploadGpu = m_Uploads.TakeGpuNanoseconds();
			metrics->GpuMemory = m_Device.GetMemory().GetStats().AllocatedBytes;
		}
		if (!m_HasPresentedFrame)
		{
			Log(LogLevel::Info, "First Vulkan frame presented");
			m_HasPresentedFrame = true;
		}
		ReportShaderReloads(frameStart);
		return RenderedCameraView{ *cameraView, extent.width, extent.height,
			static_cast<std::uint32_t>(m_SceneArea.offset.x), static_cast<std::uint32_t>(m_SceneArea.offset.y) };
	}

	VulkanContext::Impl::~Impl()
	{
		m_LitBuild.reset();
		// Material rebuilds still running finish before the device goes.
		for (auto& entry : m_MaterialPipelines)
			if (entry.Pending.valid())
				entry.Pending.wait();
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
		const auto index = m_Impl->CreateMeshSlot(vertices, indices, {}, {}, false);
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
		std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin, const MeshLods& lods)
	{
		const auto index = m_Impl->CreateMeshSlot(vertices, indices, skin, lods, true);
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
		m_Impl->m_Shaders.Watch(CheckEngineProgram);
	}

	bool VulkanContext::IsRenderViewAvailable(RenderView view) const noexcept
	{
		if (view == RenderView::Voxels)
			return m_Impl->m_Voxels.IsAvailable();
		if (view == RenderView::Probes || view == RenderView::Reflections || view == RenderView::Indirect ||
			view == RenderView::WithoutGlobalIllumination || view == RenderView::ProbeAge || view == RenderView::ProbeStates)
			return m_Impl->m_Probes.IsAvailable();
		return view != RenderView::Wireframe || m_Impl->m_PhysicalDevice.Has(VulkanFeature::FillModeNonSolid);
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

	std::span<const std::string> VulkanContext::GetPassNames() const noexcept
	{
		return m_Impl->m_Renderer ? m_Impl->m_Renderer->GetPassNames() : std::span<const std::string>{};
	}

	void VulkanContext::SetGraphicsSettings(const GraphicsSettings& settings)
	{
		auto& impl = *m_Impl;
		if (settings == impl.m_Config.Graphics)
			return;
		if (!settings.IsValid())
			throw std::invalid_argument("Unknown graphics quality or anti-aliasing, a sharpening outside 0 to 1, or a "
				"render scale that is neither 0 (automatic) nor from 0.5 to 1");
		const auto current = impl.m_Config.Graphics;
		if (settings.Quality == current.Quality && settings.Smoothing == current.Smoothing)
		{
			// Sharpening is a value of the output pass: it changes from the next frame without a rebuild.
			if (settings.Sharpening != current.Sharpening)
				Log(LogLevel::Info, std::format("Sharpening {:.2f}", settings.Sharpening));
			// The next frame resizes the scene's images (PrepareSwapchain), or goes back to the settings built last.
			if (settings.RenderScale != current.RenderScale)
			{
				if (!impl.m_FallbackGraphics)
					impl.m_FallbackGraphics = current;
				Log(LogLevel::Info, "Render scale setting: " + DescribeRenderScale(settings.RenderScale));
			}
			impl.m_Config.Graphics = settings;
			return;
		}
		const auto tier = GetQualityTier(settings.Quality, impl.m_Config);
		if (tier.ShadowedLights > MaxShadowedLights || tier.BloomLevels > VulkanBloom::MaxLevels)
			throw std::invalid_argument("Unknown graphics quality");
		// What this GPU built last, kept through several changes before the next frame.
		if (!impl.m_FallbackGraphics)
			impl.m_FallbackGraphics = current;
		// The frames in flight finish with the old renderer; the next frame builds the new one.
		impl.ResetRenderer();
		impl.UseGraphics(settings);
		Log(LogLevel::Info, std::format("Graphics quality {}, anti-aliasing {}, sharpening {:.2f}, render scale {}",
			GetQualityName(settings.Quality), GetAntiAliasingName(settings.Smoothing), settings.Sharpening,
			DescribeRenderScale(settings.RenderScale)));
	}

	GraphicsSettings VulkanContext::GetGraphicsSettings() const noexcept
	{
		return m_Impl->m_Config.Graphics;
	}

	std::optional<VulkanContext::RenderedCameraView> VulkanContext::DrawFrame(
		const CameraViewBuilder& buildView, RenderWorld* world, const SceneLighting& lighting,
		const DebugLineSet& debugLines, const OverlayFrame& overlay)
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

	void VulkanContext::SetViewRect(std::optional<ViewRect> rect)
	{
		if (rect && (rect->Width == 0 || rect->Height == 0))
			rect.reset();
		m_Impl->m_ViewRect = rect;
	}

	std::optional<VulkanContext::ViewRect> VulkanContext::GetViewRect() const noexcept
	{
		return m_Impl->m_ViewRect;
	}

	std::pair<std::uint32_t, std::uint32_t> VulkanContext::GetDrawableSize() const noexcept
	{
		if (!m_Impl->m_Swapchain)
			return { 0, 0 };
		const auto extent = m_Impl->m_Swapchain->GetExtent();
		return { extent.width, extent.height };
	}
}
