#pragma once

#include "Raven/Renderer/RenderView.hpp"
#include "Raven/Renderer/RendererConfig.hpp"

#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"
#include "Renderer/Vulkan/VulkanSwapchain.hpp"
#include "Renderer/Vulkan/VulkanColorPipeline.hpp"
#include "Renderer/Vulkan/VulkanDebugLinePipeline.hpp"
#include "Renderer/Vulkan/VulkanOverlayPipeline.hpp"
#include "Renderer/Vulkan/VulkanToneMapPipeline.hpp"
#include "Renderer/Vulkan/VulkanDrawQueue.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"
#include "Renderer/Vulkan/VulkanDepthRange.hpp"
#include "Renderer/Vulkan/VulkanEnvironment.hpp"
#include "Renderer/Vulkan/VulkanExposure.hpp"
#include "Renderer/Vulkan/VulkanAmbientOcclusion.hpp"
#include "Renderer/Vulkan/VulkanLights.hpp"
#include "Renderer/Vulkan/VulkanRenderGraph.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <span>
#include <vector>

namespace Raven
{
	struct FrameMetrics;
	class VulkanTextureDescriptors;

	// Records, submits and presents each frame (docs/VisualQualityDesign.md, T2): the frame is a render graph
	// whose passes, in order and each with its purpose, are listed in BuildGraph. Recreated with the swapchain;
	// the pipelines outlive it when the formats stay.
	class VulkanFrameRenderer
	{
	public:
		// The format the scene renders into (T4): linear HDR color.
		static constexpr VkFormat SceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		// Each pixel's motion since the previous frame, for temporal anti-aliasing (docs/VisualQualityDesign.md,
		// V-C); 65504 in both channels leaves it to the camera.
		static constexpr VkFormat SceneMotionFormat = VK_FORMAT_R16G16_SFLOAT;
		// Ambient occlusion's images (docs/VisualQualityDesign.md, V7): visibility and view depth. rgba16f is the
		// smallest float format every device can write as a storage image without an extra feature.
		static constexpr VkFormat AmbientFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		// The history's share of each resolved pixel.
		static constexpr float TemporalFeedback = 0.9f;

		// SMAA's tone-mapped input (T18): gamma-encoded 8-bit, as its luma edge detection expects.
		static constexpr VkFormat SmaaDisplayFormat = VK_FORMAT_R8G8B8A8_UNORM;

		// Smaa.hlsli's push constants, shared by the three SMAA passes.
		struct SmaaConstants
		{
			Vec4 Metrics;
			std::uint32_t Color = 0;
			std::uint32_t Edges = 0;
			std::uint32_t Weights = 0;
			std::uint32_t Area = 0;
			std::uint32_t Search = 0;
			std::uint32_t DecodeSrgb = 0;
			std::uint32_t Padding[2]{};
		};

		// The anti-aliasing the frame is built for (V-C), with SMAA's precomputed textures as bindless elements.
		struct AntiAliasingSetup
		{
			AntiAliasing Mode = AntiAliasing::Temporal;
			std::uint32_t SmaaArea = 0;
			std::uint32_t SmaaSearch = 0;
		};

		// SMAA's three passes (T18).
		struct SmaaPipelines
		{
			std::shared_ptr<const VulkanFullscreenPipeline> Edges;
			std::shared_ptr<const VulkanFullscreenPipeline> Weights;
			std::shared_ptr<const VulkanFullscreenPipeline> Blend;
		};

		// Sky.frag.hlsl's push constants (docs/VisualQualityDesign.md, V4).
		struct SkyConstants
		{
			Mat4 ClipToDirection;
			Vec4 Source;
			Vec4 Rotation;
			Vec4 Sun;
			Vec4 SunColor;
		};

		// Temporal.frag.hlsl's push constants.
		struct TemporalConstants
		{
			Mat4 Reprojection;
			std::uint32_t Color = 0;
			std::uint32_t Motion = 0;
			std::uint32_t Depth = 0;
			std::uint32_t History = 0;
			std::uint32_t Reset = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			float Feedback = 0.0f;
			float JitterX = 0.0f;
			float JitterY = 0.0f;
			float Padding[2]{};
		};

		// The lit meshes' shaders: one vertex shader and a fragment shader per view (H3).
		struct LitShaders
		{
			std::span<const std::uint32_t> Vertex;
			std::span<const std::uint32_t> Shaded;
			std::span<const std::uint32_t> Unlit;
			std::span<const std::uint32_t> Normals;
			std::span<const std::uint32_t> Wireframe;
			// The shadow pass's position-only vertex program and cut-out program (docs/VisualQualityDesign.md, T8).
			std::span<const std::uint32_t> ShadowVertex;
			std::span<const std::uint32_t> Shadow;
		};

		// Every view's pipeline, published and retired together (docs/HotReloadDesign.md, H3).
		struct LitPipelines
		{
			std::shared_ptr<const VulkanColorPipeline> Shaded;
			// The shaded pipeline with cut-out discard, for cut-out materials (docs/VisualQualityDesign.md, V2).
			std::shared_ptr<const VulkanColorPipeline> ShadedCutout;
			std::shared_ptr<const VulkanColorPipeline> Unlit;
			std::shared_ptr<const VulkanColorPipeline> Normals;
			// Null when the device lacks fillModeNonSolid.
			std::shared_ptr<const VulkanColorPipeline> Lines;
			// Shadow casters, depth only, and cut-out casters (docs/VisualQualityDesign.md, T8).
			std::shared_ptr<const VulkanColorPipeline> Shadow;
			std::shared_ptr<const VulkanColorPipeline> ShadowCutout;
			// The camera's depth prepass of opaque meshes, on the lit vertex program; Shaded then draws prepassed.
			// Cut-out meshes skip the prepass and draw ShadedCutout as before, so no alpha test has to match.
			std::shared_ptr<const VulkanColorPipeline> Depth;
		};

		// Creates lit pipelines for given attachment formats; usable on a worker thread.
		class LitPipelineFactory
		{
		public:
			std::shared_ptr<const LitPipelines> Create(const LitShaders& shaders) const;
			// A material shader's shaded pipeline (B0 contract 7).
			std::shared_ptr<const VulkanColorPipeline> CreateMaterial(std::span<const std::uint32_t> vertex,
				std::span<const std::uint32_t> fragment) const;
			// The shadow caster of a material shader with a vertex offset, which moves its shadow too, and its depth
			// prepass pipeline.
			std::shared_ptr<const VulkanColorPipeline> CreateMaterialShadow(std::span<const std::uint32_t> vertex) const;
			std::shared_ptr<const VulkanColorPipeline> CreateMaterialDepth(std::span<const std::uint32_t> vertex) const;
			// A sprite pipeline (B0 contract 4): Fill for opaque sprites, Fill with cutout, or Blend.
			std::shared_ptr<const VulkanColorPipeline> CreateSprite(std::span<const std::uint32_t> vertex,
				std::span<const std::uint32_t> fragment, VulkanColorPipeline::Mode mode, bool cutout) const;
			VkFormat GetColorFormat() const noexcept { return m_ColorFormat; }
			VkFormat GetDepthFormat() const noexcept { return m_DepthFormat; }

		private:
			friend class VulkanFrameRenderer;
			LitPipelineFactory(const VulkanDevice& device, VkFormat colorFormat, VkFormat depthFormat,
				VkDescriptorSetLayout textureLayout, VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout,
				bool lines, bool depthClamp);
			const VulkanDevice& m_Device;
			VkFormat m_ColorFormat;
			VkFormat m_DepthFormat;
			VkDescriptorSetLayout m_TextureLayout;
			VkDescriptorSetLayout m_FrameLayout;
			VkDescriptorSetLayout m_SceneLayout;
			bool m_Lines;
			bool m_DepthClamp;
		};

		// The sprites' pipelines (B0 contract 4), from one vertex and one fragment program; they share the
		// lit pipelines' layout, so the scene's sets stay bound between them.
		struct SpritePipelines
		{
			std::shared_ptr<const VulkanColorPipeline> Opaque;
			std::shared_ptr<const VulkanColorPipeline> Cutout;
			std::shared_ptr<const VulkanColorPipeline> Blend;
		};

		// Pipelines depend only on attachment formats, so a recreated renderer can keep them.
		struct Pipelines
		{
			std::shared_ptr<const LitPipelines> Lit;
			std::shared_ptr<const SpritePipelines> Sprites;
			std::shared_ptr<const VulkanDebugLinePipeline> DebugLines;
			std::shared_ptr<const VulkanOverlayPipeline> Overlay;
			std::shared_ptr<const VulkanToneMapPipeline> ToneMap;
			std::shared_ptr<const VulkanFullscreenPipeline> Temporal;
			std::shared_ptr<const SmaaPipelines> Smaa;
			std::shared_ptr<const VulkanFullscreenPipeline> Sky;
			AntiAliasing Smoothing = AntiAliasing::Temporal;
			VkFormat OutputFormat = VK_FORMAT_UNDEFINED;
			VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
		};

		// Every engine program the renderer's own pipelines use.
		struct Shaders
		{
			LitShaders Lit;
			std::span<const std::uint32_t> SpriteVertex;
			std::span<const std::uint32_t> SpriteFragment;
			std::span<const std::uint32_t> DebugLineVertex;
			std::span<const std::uint32_t> DebugLineFragment;
			std::span<const std::uint32_t> OverlayVertex;
			std::span<const std::uint32_t> OverlayFragment;
			std::span<const std::uint32_t> ToneMapVertex;
			std::span<const std::uint32_t> ToneMapFragment;
			// Temporal anti-aliasing's resolve, drawn with the tone map's full-screen triangle (V-C).
			std::span<const std::uint32_t> TemporalFragment;
			// SMAA's three passes, drawn with the same triangle (T18).
			std::span<const std::uint32_t> SmaaEdgesFragment;
			std::span<const std::uint32_t> SmaaWeightsFragment;
			std::span<const std::uint32_t> SmaaBlendFragment;
			// The sky behind the scene (V4), with the same triangle.
			std::span<const std::uint32_t> SkyFragment;
		};

		// shadowResolution is one cascade's side in texels; the atlas holds four.
		VulkanFrameRenderer(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
			const VulkanSwapchain& swapchain, std::uint32_t graphicsFamily, VulkanTextureDescriptors& bindless,
			VkDescriptorSetLayout frameLayout, VulkanGpuScene& scene, VulkanDepthRange& depthRange,
			VulkanEnvironment& environment, VulkanExposure& exposure, VulkanLights& lights, VulkanAmbientOcclusion& ambient,
			const Shaders& shaders,
			VulkanFrameTimeline& timeline, std::uint32_t shadowResolution, const AntiAliasingSetup& antiAliasing,
			const Pipelines* reuse = nullptr);
		LitPipelineFactory GetLitPipelineFactory() const;
		Pipelines GetPipelines() const;
		bool IsCurrent(const LitPipelineFactory& factory) const noexcept;
		void UseLitPipelines(std::shared_ptr<const LitPipelines> pipelines) noexcept;
		void ReplaceSpritePipelines(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceDebugLinePipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceOverlayPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceToneMapPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceTemporalPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceSkyPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceSmaaPipelines(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> edges,
			std::span<const std::uint32_t> weights, std::span<const std::uint32_t> blend);
		// Material pipelines by key minus one; null entries draw with the shaded lit pipeline. Shadow casters and
		// depth prepass pipelines likewise, null for materials without a vertex offset, which use the lit ones.
		void SetMaterialPipelines(std::vector<std::shared_ptr<const VulkanColorPipeline>> pipelines,
			std::vector<std::shared_ptr<const VulkanColorPipeline>> shadows,
			std::vector<std::shared_ptr<const VulkanColorPipeline>> depths) noexcept
		{
			m_MaterialPipelines = std::move(pipelines);
			m_MaterialShadows = std::move(shadows);
			m_MaterialDepths = std::move(depths);
		}
		// The render graph's passes in order, for timing reports.
		std::span<const std::string> GetPassNames() const noexcept { return m_Graph->GetPassNames(); }
		// The depth range the camera drew in the most recent completed frame that drew any
		// (docs/VisualQualityDesign.md, T8).
		std::optional<VulkanDepthRange::Range> GetDrawnDepthRange() const noexcept { return m_DrawnDepth; }
		// The EV100 the most recent completed frame with automatic exposure measured (docs/VisualQualityDesign.md, V5).
		std::optional<float> TakeMeasuredEv100() noexcept { return std::exchange(m_MeasuredEv100, std::nullopt); }
		~VulkanFrameRenderer();

		// False requests swapchain recreation. The caller waits for idle before destruction.
		// The GPU scene was planned for this frame; lit meshes come only from it (G7).
		bool Draw(const VulkanSwapchain& swapchain, VkQueue graphics, VkQueue present,
			const VulkanDrawQueue& queue, const VulkanMeshPool& meshes, VkDescriptorSet bindlessTextures,
			FrameMetrics* metrics, RenderView view = RenderView::Shaded);

		VulkanFrameRenderer(const VulkanFrameRenderer&) = delete;
		VulkanFrameRenderer& operator=(const VulkanFrameRenderer&) = delete;

	private:
		struct Frame
		{
			VkCommandBuffer Commands = VK_NULL_HANDLE;
			VkSemaphore ImageAvailable = VK_NULL_HANDLE;
			// Timeline value signaled by this slot's last submission; 0 before the first one.
			std::uint64_t Submitted = 0;
			// Frame uniform and instances (R4). Only this slot's submissions read it, so waiting for
			// the slot covers its previous contents.
			VulkanUploadRing Ring;
			// Names the ring's frame uniform; rewritten when the ring is replaced.
			VkDescriptorSet FrameSet = VK_NULL_HANDLE;
			// The frame whose pass timings the slot's next read reports.
			std::int64_t TimestampFrame = 0;
		};

		struct RingOffsets
		{
			VkDeviceSize DebugLines = 0;
			VkDeviceSize Overlay = 0;
			std::vector<VkDeviceSize> Uploads;
			// The camera's and each shadow cascade's culling planes.
			std::array<VkDeviceSize, FirstLocalShadowView + MaxShadowedLights> CullPlanes{};
		};

		// What the passes record for the frame being recorded; valid only during Record.
		struct Recording
		{
			Frame* Slot = nullptr;
			const VulkanDrawQueue* Queue = nullptr;
			const VulkanMeshPool* Meshes = nullptr;
			VkDescriptorSet Bindless = VK_NULL_HANDLE;
			const RingOffsets* Offsets = nullptr;
			RenderView View = RenderView::Shaded;
		};

		RingOffsets Upload(Frame& frame, const VulkanDrawQueue& queue, RenderView view);
		void BuildGraph(const VulkanSwapchain& swapchain);
		void DeclareImages();
		void AddPreparePasses();
		void AddShadowPasses();
		void AddScenePasses();
		void AddOutputPasses();
		void RecordAmbientTrace(const VulkanRenderGraph::PassContext& context) const;
		void RecordAmbientBlur(const VulkanRenderGraph::PassContext& context) const;
		void RecordPrepare(const VulkanRenderGraph::PassContext& context) const;
		void RecordShadows(const VulkanRenderGraph::PassContext& context) const;
		void RecordLocalShadows(const VulkanRenderGraph::PassContext& context) const;
		void RecordDepth(const VulkanRenderGraph::PassContext& context) const;
		// Whether the view's meshes draw prepassed (the views that draw with the shaded pipelines).
		// Whether the view shows the scene's light, which automatic exposure measures; the others (unlit, normals,
		// ambient occlusion) hold the exposure where it was, so switching back needs no readaptation.
		static bool MeasuresExposure(RenderView view) noexcept
		{
			return view == RenderView::Shaded || view == RenderView::ShadowCascades || view == RenderView::Wireframe;
		}
		static bool UsesDepthPrepass(RenderView view) noexcept
		{
			return view == RenderView::Shaded || view == RenderView::ShadowCascades || view == RenderView::Wireframe ||
				view == RenderView::AmbientOcclusion;
		}
		void RecordSky(const VulkanRenderGraph::PassContext& context) const;
		void RecordScene(const VulkanRenderGraph::PassContext& context) const;
		void RecordTemporal(const VulkanRenderGraph::PassContext& context) const;
		void RecordToneMap(const VulkanRenderGraph::PassContext& context, VulkanRenderGraph::ImageId input, bool encodeSrgb) const;
		SmaaConstants GetSmaaConstants(const VulkanRenderGraph::PassContext& context) const;
		// The tone map's target: the swapchain, or SMAA's display image.
		VkFormat GetToneMapFormat() const noexcept
		{
			return m_AntiAliasing.Mode == AntiAliasing::Smaa ? SmaaDisplayFormat : m_OutputFormat;
		}
		void RecordOutput(const VulkanRenderGraph::PassContext& context) const;
		void Record(Frame& frame, std::uint32_t imageIndex, bool timed);
		void Destroy() noexcept;

		// These owners outlive the renderer and its per-frame buffers.
		const VulkanDevice& m_DeviceOwner;
		const VulkanPhysicalDevice& m_PhysicalDevice;
		VulkanFrameTimeline& m_Timeline;
		VulkanTextureDescriptors& m_Bindless;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkFormat m_OutputFormat = VK_FORMAT_UNDEFINED;
		VkFormat m_DepthFormat = VK_FORMAT_UNDEFINED;
		std::shared_ptr<const LitPipelines> m_LitPipelines;
		std::vector<std::shared_ptr<const VulkanColorPipeline>> m_MaterialPipelines;
		std::vector<std::shared_ptr<const VulkanColorPipeline>> m_MaterialShadows;
		std::vector<std::shared_ptr<const VulkanColorPipeline>> m_MaterialDepths;
		VkDescriptorSetLayout m_FrameLayout = VK_NULL_HANDLE;
		// Owned by the context; outlive the renderer.
		VulkanGpuScene& m_Scene;
		VulkanDepthRange& m_DepthRange;
		VulkanEnvironment& m_Environment;
		VulkanExposure& m_Exposure;
		VulkanLights& m_Lights;
		VulkanAmbientOcclusion& m_Ambient;
		// The local lights each slot's frame lists.
		std::array<std::uint32_t, VulkanRenderGraph::FrameSlots> m_LightCounts{};
		std::optional<float> m_MeasuredEv100;
		std::shared_ptr<const VulkanFullscreenPipeline> m_Sky;
		std::optional<VulkanDepthRange::Range> m_DrawnDepth;
		std::shared_ptr<const SpritePipelines> m_SpritePipelines;
		std::shared_ptr<const VulkanDebugLinePipeline> m_DebugLines;
		std::shared_ptr<const VulkanOverlayPipeline> m_Overlay;
		std::shared_ptr<const VulkanToneMapPipeline> m_ToneMap;
		std::shared_ptr<const VulkanFullscreenPipeline> m_Temporal;
		std::shared_ptr<const SmaaPipelines> m_Smaa;
		AntiAliasingSetup m_AntiAliasing;
		VkCommandPool m_CommandPool = VK_NULL_HANDLE;
		VkDescriptorPool m_FramePool = VK_NULL_HANDLE;
		VkExtent2D m_Extent{};
		std::size_t m_ImageCount = 0;
		std::unique_ptr<VulkanRenderGraph> m_Graph;
		VulkanRenderGraph::ImageId m_SceneColor = 0;
		VulkanRenderGraph::ImageId m_SceneDepth = 0;
		VulkanRenderGraph::ImageId m_SceneMotion = 0;
		VulkanRenderGraph::ImageId m_Resolved = 0;
		// SMAA's images (T18).
		VulkanRenderGraph::ImageId m_Display = 0;
		VulkanRenderGraph::ImageId m_SmaaEdges = 0;
		VulkanRenderGraph::ImageId m_SmaaWeights = 0;
		// Frames this renderer has recorded; before the first, there is no history.
		std::uint64_t m_ResolvedFrames = 0;
		// Four shadow cascades in the quarters of one depth image (docs/VisualQualityDesign.md, T8).
		VulkanRenderGraph::ImageId m_ShadowAtlas = 0;
		// The local lights' shadow tiles (V6b).
		VulkanRenderGraph::ImageId m_LocalShadowAtlas = 0;
		// Ambient occlusion, traced and blurred (V7).
		VulkanRenderGraph::ImageId m_AmbientTraced = 0;
		VulkanRenderGraph::ImageId m_AmbientBlurred = 0;
		// Counts recorded frames, so ambient occlusion's noise turns from frame to frame under temporal anti-aliasing.
		mutable std::uint32_t m_AmbientFrame = 0;
		std::uint32_t m_ShadowResolution = 0;
		Recording m_Recording;
		std::array<Frame, VulkanRenderGraph::FrameSlots> m_Frames{};
		std::vector<double> m_PassTimes;
		// Reacquiring an image makes its presentation semaphore safe to reuse.
		std::vector<VkSemaphore> m_RenderFinished;
		std::size_t m_FrameIndex = 0;
	};
}
