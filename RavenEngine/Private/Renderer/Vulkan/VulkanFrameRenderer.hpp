#pragma once

#include "Raven/Renderer/RenderView.hpp"
#include "Raven/Renderer/RendererConfig.hpp"

#include "Renderer/QualityTiers.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"
#include "Renderer/Vulkan/VulkanSwapchain.hpp"
#include "Renderer/Vulkan/VulkanColorPipeline.hpp"
#include "Renderer/Vulkan/VulkanDebugLinePipeline.hpp"
#include "Renderer/Vulkan/VulkanOverlayPipeline.hpp"
#include "Renderer/Vulkan/VulkanFullscreenPipeline.hpp"
#include "Renderer/Vulkan/VulkanDrawQueue.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"
#include "Renderer/Vulkan/VulkanSkinning.hpp"
#include "Renderer/Vulkan/VulkanDepthRange.hpp"
#include "Renderer/Vulkan/VulkanEnvironment.hpp"
#include "Renderer/Vulkan/VulkanExposure.hpp"
#include "Renderer/Vulkan/VulkanAmbientOcclusion.hpp"
#include "Renderer/Vulkan/VulkanBloom.hpp"
#include "Renderer/Vulkan/VulkanLights.hpp"
#include "Renderer/Vulkan/VulkanOutlines.hpp"
#include "Renderer/Vulkan/VulkanProbes.hpp"
#include "Renderer/Vulkan/VulkanRenderGraph.hpp"
#include "Renderer/Vulkan/VulkanVoxels.hpp"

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
		// Bloom's levels (V8): HDR light, read back while the chain is built.
		static constexpr VkFormat BloomFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		// The outline image and its spreading step (V8): the outline's sRGB color, and its width or distance in A.
		static constexpr VkFormat OutlineFormat = VK_FORMAT_R8G8B8A8_UNORM;
		// The outline view's culling list, after every shadow view's (V8).
		static constexpr std::uint32_t OutlineCullView = FirstLocalShadowView + MaxShadowedLights;
		// The culling list of the voxel copy's level being filled (docs/GlobalIlluminationDesign.md, G1), after it.
		static constexpr std::uint32_t VoxelCullView = OutlineCullView + 1;
		// The camera's late list with occlusion culling (docs/CrowdsDesign.md, section 21), after it.
		static constexpr std::uint32_t LateCameraView = VoxelCullView + 1;
		// The history's share of each resolved pixel.
		static constexpr float TemporalFeedback = 0.9f;
		// How far a mesh's simpler LOD may stray outside the camera's view (docs/CrowdsDesign.md, CR2), where
		// QualityTier::LodError decides. In a shadow view, texels: within what a receiver moves along its normal
		// (RAVEN_SHADOW_NORMAL_OFFSET and up to RAVEN_SHADOW_GRAZING_OFFSET more), since a LOD's shadow would otherwise
		// fall on the finer one the camera draws. An error is the farthest a LOD strays, so little of it reaches this far.
		static constexpr float ShadowLodError = 2.5f;
		// A shadow view leaves out casters whose box is smaller than this many of its texels, corner to corner (CR4): the
		// shadow filter spreads what they would cover over at least as many, so hardly a trace of it is left.
		static constexpr float SmallestCasterTexels = 3.0f;
		// In the voxel copy, a share of the voxel being filled.
		static constexpr float VoxelLodError = 0.25f;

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
			// Where the scene area starts in the output, for the pass that writes it; zero for the others.
			std::int32_t Origin[2]{};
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
		// ToneMap.frag.hlsl's push constants (docs/VisualQualityDesign.md, T4 and V5): the HDR image's bindless element,
		// whether the target needs the shader to encode sRGB itself, and the camera's look.
		struct ToneMapConstants
		{
			std::uint32_t Input = 0;
			std::uint32_t EncodeSrgb = 0;
			// RAVEN_TONE_MAPPER_* (Raven/Limits.hlsli).
			std::uint32_t Curve = 0;
			// The grading table's bindless element, 0 for none.
			std::uint32_t Table = 0;
			// RGB: white-balance gains; W: contrast.
			Vec4 Balance{ 1.0f, 1.0f, 1.0f, 1.0f };
			float Saturation = 1.0f;
			// Bloom's largest level (V8, T11), 0 for none, and the share of light it spreads.
			std::uint32_t Bloom = 0;
			float BloomStrength = 0.0f;
			// The chain's level count (V10), which the glow is the mean of.
			std::uint32_t BloomLevels = 0;
			// The outline's lines and its tiles (V8, V10), 0 for no outlines.
			std::uint32_t Outline = 0;
			std::uint32_t OutlineTiles = 0;
			// RAVEN_SHOW_* (Raven/Limits.hlsli): the look, the values as they are, or overdraw counts (T14).
			std::uint32_t Show = RAVEN_SHOW_LOOK;
			// Sharpening after temporal anti-aliasing (V10), 0 for none and 1 the most.
			float Sharpening = 0.0f;
			// Where the scene area starts in the target: pixel positions minus this are positions in the area.
			std::int32_t Origin[2]{};
			// The scene's render size over the area's size: positions in the area times this address the scene's images.
			float SceneScale[2]{ 1.0f, 1.0f };
		};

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
			// The outline pass's program (V8), on the lit vertex program.
			std::span<const std::uint32_t> Outline;
			// The LOD view's program (docs/CrowdsDesign.md, CR2), on the lit vertex program.
			std::span<const std::uint32_t> Lods;
		};

		// The shaded program's pipelines, one for each set of what a frame's surfaces read (GetShadedVariant): each
		// compiles out the rest, which Apple's GPUs pay for even where a frame skips it
		// (docs/GlobalIlluminationDesign.md, G8).
		enum class ShadedVariant : std::uint8_t
		{
			// The debug views and GI, chosen at run time from the frame uniform: the debug views' frames.
			DebugViews,
			// GI without the debug views: the frames whose surfaces the probes light.
			GlobalIllumination,
			// Neither: the frames whose surfaces the sky lights alone.
			Sky,
			Count
		};
		static constexpr std::size_t ShadedVariantCount = static_cast<std::size_t>(ShadedVariant::Count);
		using ShadedPipelines = std::array<std::shared_ptr<const VulkanColorPipeline>, ShadedVariantCount>;
		// Material shaders' pipelines by key minus one (B0 contract 7); null for a material without one.
		using MaterialTable = std::vector<std::shared_ptr<const VulkanColorPipeline>>;

		// Every view's pipeline, published and retired together (docs/HotReloadDesign.md, H3).
		struct LitPipelines
		{
			ShadedPipelines Shaded;
			// The shaded pipelines with cut-out discard, for cut-out materials (docs/VisualQualityDesign.md, V2).
			ShadedPipelines ShadedCutout;
			std::shared_ptr<const VulkanColorPipeline> Unlit;
			std::shared_ptr<const VulkanColorPipeline> Normals;
			std::shared_ptr<const VulkanColorPipeline> Lods;
			// Null when the device lacks fillModeNonSolid.
			std::shared_ptr<const VulkanColorPipeline> Lines;
			// Shadow casters, depth only, and cut-out casters (docs/VisualQualityDesign.md, T8).
			std::shared_ptr<const VulkanColorPipeline> Shadow;
			std::shared_ptr<const VulkanColorPipeline> ShadowCutout;
			// The camera's depth prepass of opaque meshes, on the lit vertex program; Shaded then draws prepassed.
			// Cut-out meshes skip the prepass and draw ShadedCutout as before, so no alpha test has to match.
			std::shared_ptr<const VulkanColorPipeline> Depth;
			// Outlined meshes into the outline image (V8); cut-out materials discard in its program.
			std::shared_ptr<const VulkanColorPipeline> Outline;
			// The overdraw view's counts (V10, T14) on the shaded program, prepassed and cut-out as the shaded view draws.
			std::shared_ptr<const VulkanColorPipeline> Overdraw;
			std::shared_ptr<const VulkanColorPipeline> OverdrawCutout;
		};

		// Creates lit pipelines for given attachment formats; usable on a worker thread.
		class LitPipelineFactory
		{
		public:
			std::shared_ptr<const LitPipelines> Create(const LitShaders& shaders) const;
			// A material shader's shaded pipelines (B0 contract 7).
			ShadedPipelines CreateMaterial(std::span<const std::uint32_t> vertex,
				std::span<const std::uint32_t> fragment) const;
			// The shadow caster of a material shader with a vertex offset, which moves its shadow too, and its depth
			// prepass pipeline.
			std::shared_ptr<const VulkanColorPipeline> CreateMaterialShadow(std::span<const std::uint32_t> vertex) const;
			std::shared_ptr<const VulkanColorPipeline> CreateMaterialDepth(std::span<const std::uint32_t> vertex) const;
			// Its outline pipeline (V8), with the engine's outline program.
			std::shared_ptr<const VulkanColorPipeline> CreateMaterialOutline(std::span<const std::uint32_t> vertex,
				std::span<const std::uint32_t> outline) const;
			// A sprite pipeline (B0 contract 4): Fill for opaque sprites, Fill with cutout, or Blend; each also counts for
			// the overdraw view (T14).
			std::shared_ptr<const VulkanColorPipeline> CreateSprite(std::span<const std::uint32_t> vertex,
				std::span<const std::uint32_t> fragment, VulkanColorPipeline::Mode mode, bool cutout,
				bool overdraw = false) const;
			VkFormat GetColorFormat() const noexcept { return m_ColorFormat; }
			VkFormat GetDepthFormat() const noexcept { return m_DepthFormat; }

		private:
			friend class VulkanFrameRenderer;
			LitPipelineFactory(const VulkanDevice& device, VkFormat colorFormat, VkFormat depthFormat,
				VkDescriptorSetLayout textureLayout, VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout,
				bool lines, bool depthClamp);
			// The description every pipeline of this factory shares, for mode.
			VulkanColorPipeline::Desc Describe(VulkanColorPipeline::Mode mode, std::span<const std::uint32_t> vertex,
				std::span<const std::uint32_t> fragment, std::span<const ShaderStageVariable> inputs) const;
			// Every variant of the shaded pipeline desc describes.
			ShadedPipelines CreateShaded(VulkanColorPipeline::Desc desc) const;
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
			// The same three counting for the overdraw view (V10, T14).
			std::shared_ptr<const VulkanColorPipeline> OverdrawOpaque;
			std::shared_ptr<const VulkanColorPipeline> OverdrawCutout;
			std::shared_ptr<const VulkanColorPipeline> OverdrawBlend;
		};

		// Every pipeline the renderer draws with except material shaders', held and replaced whole.
		struct PipelineSet
		{
			std::shared_ptr<const LitPipelines> Lit;
			std::shared_ptr<const SpritePipelines> Sprites;
			std::shared_ptr<const VulkanDebugLinePipeline> DebugLines;
			std::shared_ptr<const VulkanDebugLinePipeline> DebugLinesOnTop;
			std::shared_ptr<const VulkanOverlayPipeline> Overlay;
			std::shared_ptr<const VulkanFullscreenPipeline> ToneMap;
			std::shared_ptr<const VulkanFullscreenPipeline> Temporal;
			std::shared_ptr<const SmaaPipelines> Smaa;
			std::shared_ptr<const VulkanFullscreenPipeline> Sky;

			bool IsComplete() const noexcept
			{
				return Lit && Sprites && DebugLines && DebugLinesOnTop && Overlay && ToneMap && Temporal && Smaa && Sky;
			}
		};

		// Pipelines depend only on attachment formats and the anti-aliasing mode, so a recreated renderer with the
		// same ones keeps them.
		struct Pipelines
		{
			PipelineSet Set;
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

		// quality is the tier's sizes and counts (V10): a change rebuilds the frame renderer. The scene is rendered at
		// renderExtent, at most sceneArea's size, and scaled to sceneArea once, in the tone map.
		VulkanFrameRenderer(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
			const VulkanSwapchain& swapchain, VkRect2D sceneArea, VkExtent2D renderExtent, std::uint32_t graphicsFamily,
			VulkanTextureDescriptors& bindless, VkDescriptorSetLayout frameLayout, VulkanGpuScene& scene, VulkanSkinning& skinning, VulkanDepthRange& depthRange,
			VulkanEnvironment& environment, VulkanExposure& exposure, VulkanLights& lights, VulkanAmbientOcclusion& ambient,
			VulkanBloom& bloom, VulkanOutlines& outlines, VulkanVoxels& voxels, VulkanProbes& probes, const Shaders& shaders,
			VulkanFrameTimeline& timeline, const QualityTier& quality, const AntiAliasingSetup& antiAliasing,
			const Pipelines* reuse = nullptr);
		// Waits for the frames in flight and builds the render graph again for another scene area or render size.
		// Temporal history starts again; pipelines, the drawn depth range, the measured exposure and GI's placement stay.
		// After an exception the renderer has no usable graph: the caller destroys it.
		void Resize(const VulkanSwapchain& swapchain, VkRect2D sceneArea, VkExtent2D renderExtent);
		LitPipelineFactory GetLitPipelineFactory() const;
		Pipelines GetPipelines() const;
		bool IsCurrent(const LitPipelineFactory& factory) const noexcept;
		void UseLitPipelines(std::shared_ptr<const LitPipelines> pipelines) noexcept;
		void ReplaceSpritePipelines(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceDebugLinePipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		void ReplaceOverlayPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment);
		// The full-screen pipelines reload as one group: each builds its candidate and adds the swap.
		void PrepareToneMapPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment,
			VulkanPipelineSwaps& swaps);
		void PrepareTemporalPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment,
			VulkanPipelineSwaps& swaps);
		void PrepareSkyPipeline(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment,
			VulkanPipelineSwaps& swaps);
		void PrepareSmaaPipelines(std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> edges,
			std::span<const std::uint32_t> weights, std::span<const std::uint32_t> blend, VulkanPipelineSwaps& swaps);
		// Material pipelines by key minus one, one table per shaded variant; null entries draw with the shaded lit
		// pipelines. Shadow casters, depth prepass and outline pipelines likewise, null for materials without a vertex
		// offset, which use the lit ones.
		void SetMaterialPipelines(std::array<MaterialTable, ShadedVariantCount> pipelines, MaterialTable shadows,
			MaterialTable depths, MaterialTable outlines) noexcept
		{
			m_MaterialPipelines = std::move(pipelines);
			m_MaterialShadows = std::move(shadows);
			m_MaterialDepths = std::move(depths);
			m_MaterialOutlines = std::move(outlines);
		}
		// The render graph's passes in order, for timing reports.
		std::span<const std::string> GetPassNames() const noexcept { return m_Graph->GetPassNames(); }
		// Whether the view culls by occlusion (docs/CrowdsDesign.md, section 21): the tier does, and the view draws the
		// depth prepass it tests against. Such a frame draws the camera's commands twice, once for each list.
		bool Occludes(RenderView view) const noexcept { return m_Quality.Occlusion && UsesDepthPrepass(view); }
		// The depth range the camera drew in the most recent completed frame that drew any
		// (docs/VisualQualityDesign.md, T8).
		std::optional<VulkanDepthRange::Range> GetDrawnDepthRange() const noexcept { return m_DrawnDepth; }
		// Forgets the depth ranges of the frames drawn so far, after a cut or a resize: they would hold the shadow
		// cascades to another place or size (ShadowFitHold).
		void ForgetDrawnDepth() noexcept
		{
			m_DrawnDepth.reset();
			for (auto& frame : m_Frames)
				frame.RangeCurrent = false;
		}
		// The EV100 the most recent completed frame with automatic exposure measured (docs/VisualQualityDesign.md, V5).
		std::optional<float> TakeMeasuredEv100() noexcept { return std::exchange(m_MeasuredEv100, std::nullopt); }
		// How long the latest Draw spent in the driver calls that can wait for the GPU or the display: the timeline wait,
		// image acquisition, the submit and the present.
		double GetBlockedSeconds() const noexcept { return static_cast<double>(m_BlockedNanoseconds) * 1e-9; }
		~VulkanFrameRenderer();

		// False requests swapchain recreation. The caller waits for idle before destruction.
		// The GPU scene was planned for this frame; lit meshes come only from it (G7).
		bool Draw(const VulkanSwapchain& swapchain, VkQueue graphics, VkQueue present,
			const VulkanDrawQueue& queue, const VulkanMeshPool& meshes, VkDescriptorSet bindlessTextures,
			FrameMetrics* metrics, RenderView view = RenderView::Shaded);

		VulkanFrameRenderer(const VulkanFrameRenderer&) = delete;
		VulkanFrameRenderer& operator=(const VulkanFrameRenderer&) = delete;

	private:
		// The constructor's pipelines: `reuse`'s when the attachment formats allow, otherwise built from `shaders`.
		void CreatePipelines(const Shaders& shaders, const Pipelines* reuse);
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
			// Whether the slot's last frame measured its depth range since the last ForgetDrawnDepth.
			bool RangeCurrent = false;
		};

		struct RingOffsets
		{
			VkDeviceSize DebugLines = 0;
			VkDeviceSize DebugLinesOnTop = 0;
			VkDeviceSize Overlay = 0;
			std::vector<VkDeviceSize> Uploads;
			// The camera's and each shadow cascade's culling planes.
			std::array<VkDeviceSize, FirstLocalShadowView + MaxShadowedLights> CullPlanes{};
			// The voxel copy's level this frame fills, if any, and its box's culling planes (G1).
			std::optional<VulkanVoxels::Selection> Voxelized;
			VkDeviceSize VoxelPlanes = 0;
			// With occlusion culling this frame, the rows of the matrix the camera's depth is drawn with (section 21).
			std::optional<VkDeviceSize> Occlusion;
			// The probe grids this frame keeps and updates (G2).
			VulkanProbes::Plan Probed;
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
			// Whether the frame is measured: only then are the visible counts read back (CQ2-RFRAME-03).
			bool Timed = false;
		};

		RingOffsets Upload(Frame& frame, const VulkanDrawQueue& queue, RenderView view);
		// Upload's parts: GI's voxel fill and probes for the frame, if the view keeps them (G1, G2); the local lights
		// and decals that reach the view and their cluster slices (V6, V8, G4); and the culling inputs (each view's
		// planes, and the occlusion matrix where the view culls by occlusion).
		void PlanIndirectLight(const VulkanDrawQueue& queue, RenderView view, FrameUniformData& frameData,
			std::optional<VulkanVoxels::Selection>& voxelized, VulkanProbes::Plan& probed);
		void ListLocalLights(const VulkanDrawQueue& queue, const Vec3& viewer, const VulkanProbes::Plan& probed,
			FrameUniformData& frameData);
		void PushCullInputs(Frame& frame, const VulkanDrawQueue& queue, RenderView view, RingOffsets& offsets);
		void BuildGraph(const VulkanSwapchain& swapchain);
		void DeclareImages();
		void AddPreparePasses();
		void AddShadowPasses();
		void AddScenePasses();
		// GI's passes on the view's surfaces, between ambient occlusion and the scene pass (G3, G5, GI-G step 6).
		void AddSurfacePasses();
		void AddOutlinePasses();
		void AddOutputPasses();
		void RecordAmbientTrace(const VulkanRenderGraph::PassContext& context) const;
		void RecordAmbientBlur(const VulkanRenderGraph::PassContext& context) const;
		// Bloom's chain from input, the HDR image the output pass tone-maps (V8).
		void AddBloomPass(VulkanRenderGraph::ImageId input);
		bool UsesBloom() const noexcept;
		// Outlines (V8): drawn only while the world has outlined objects.
		bool UsesOutlines() const noexcept;
		void RecordOutlines(const VulkanRenderGraph::PassContext& context) const;
		// How far a simpler LOD may stray where the camera draws it: QualityTier::LodError pixels.
		VulkanGpuScene::LodTolerance CameraTolerance(const VulkanDrawQueue& queue) const noexcept;
		// Every view the frame culls: the camera's list or lists, the shadow cascades and lights, the outlines and
		// the voxel copy's level. Returns how many it filled.
		using CullViews = std::array<VulkanGpuScene::CullView, LateCameraView + 1>;
		std::uint32_t GatherCullViews(std::size_t slot, CullViews& views) const;
		void RecordPrepare(const VulkanRenderGraph::PassContext& context) const;
		void RecordShadows(const VulkanRenderGraph::PassContext& context) const;
		void RecordLocalShadows(const VulkanRenderGraph::PassContext& context) const;
		// The camera's culling of view, the early or late list where the frame culls by occlusion (section 21).
		VulkanGpuScene::CullView CameraCull(std::uint32_t view, VulkanGpuScene::OcclusionPhase phase) const;
		// The depth of the camera's list: the early one, or the late one, which the Late depth pass adds.
		void RecordDepth(const VulkanRenderGraph::PassContext& context, std::uint32_t list) const;
		// Between them: the depth pyramid and the late list's culling.
		void RecordOcclusion(const VulkanRenderGraph::PassContext& context) const;
		// Draws the camera's lists, both where the frame culls by occlusion, each range with what pipelineFor gives it.
		void RecordCameraLists(const VulkanRenderGraph::PassContext& context, const VulkanGpuScene::PipelineFor& pipelineFor,
			std::uint32_t pushedView) const;
		// Whether the view shows the scene's light, which automatic exposure measures; the others (unlit, normals,
		// ambient occlusion, roughness, metallic, overdraw) hold the exposure where it was, so switching back needs no
		// readaptation.
		static bool MeasuresExposure(RenderView view) noexcept
		{
			return view == RenderView::Shaded || view == RenderView::ShadowCascades || view == RenderView::Wireframe ||
				ShowsProbeSpheres(view);
		}
		// What the frame uniform's debug word asks the shaded program for: the views that draw with the shaded
		// pipelines and change only what RavenShade returns (T14).
		static VulkanFrameDebugView GetDebugView(RenderView view) noexcept
		{
			switch (view)
			{
			case RenderView::ShadowCascades: return VulkanFrameDebugView::ShadowCascades;
			case RenderView::AmbientOcclusion: return VulkanFrameDebugView::AmbientOcclusion;
			case RenderView::Roughness: return VulkanFrameDebugView::Roughness;
			case RenderView::Metallic: return VulkanFrameDebugView::Metallic;
			case RenderView::Reflections: return VulkanFrameDebugView::Reflections;
			case RenderView::Indirect: return VulkanFrameDebugView::Indirect;
			default: return VulkanFrameDebugView::None;
			}
		}
		// The views that draw GI's probes as spheres over the shaded scene (G2, G6, GI-G step 1).
		static bool ShowsProbeSpheres(RenderView view) noexcept
		{
			return view == RenderView::Probes || view == RenderView::ProbeAge || view == RenderView::ProbeStates;
		}
		// Whether the view draws the shaded scene, perhaps with something over it: the probe views' spheres, or the shaded
		// scene without GI.
		static bool ShadesLikeShaded(RenderView view) noexcept
		{
			return ShowsProbeSpheres(view) || view == RenderView::WithoutGlobalIllumination;
		}
		// Whether the view's meshes draw prepassed (the views that draw with the shaded pipelines, and the overdraw view,
		// which counts what they shade).
		static bool UsesDepthPrepass(RenderView view) noexcept
		{
			return view == RenderView::Shaded || view == RenderView::Wireframe || view == RenderView::Overdraw ||
				ShadesLikeShaded(view) || GetDebugView(view) != VulkanFrameDebugView::None;
		}
		// Whether the output pass shows the scene image's values as they are rather than through the camera's look:
		// the views of material and occlusion values (T14), voxels and LODs.
		static bool ShowsValues(RenderView view) noexcept
		{
			return view == RenderView::AmbientOcclusion || view == RenderView::Roughness || view == RenderView::Metallic ||
				view == RenderView::Voxels || view == RenderView::Lods;
		}
		// The views that show GI's parts, which turn them on at any tier (T8).
		static bool ShowsGlobalIllumination(RenderView view) noexcept
		{
			return view == RenderView::Voxels || view == RenderView::Reflections || view == RenderView::Indirect ||
				ShowsProbeSpheres(view);
		}
		// Whether the frame keeps the voxel copy current: the tier keeps it (T7), or a GI view shows it.
		bool KeepsVoxels(RenderView view) const noexcept
		{
			return m_Voxels.IsAvailable() && (m_Quality.Voxels || ShowsGlobalIllumination(view));
		}
		// The probe grids the frame keeps and how many probes it updates: the tier's (T7), or high's while the probe or
		// reflection view shows them; none without the voxel copy.
		std::array<std::uint32_t, 2> GetProbeBudget(RenderView view) const noexcept
		{
			if (!m_Probes.IsAvailable() || !KeepsVoxels(view))
				return { 0, 0 };
			if (ShowsGlobalIllumination(view) && view != RenderView::Voxels && m_Quality.ProbeCascades == 0)
				return { RAVEN_PROBE_CASCADES, RAVEN_PROBE_MAX_UPDATES };
			return { m_Quality.ProbeCascades, m_Quality.ProbeUpdates };
		}
		// GI's placement for the frame (G5b): the camera, its centre ray's direction, and the depths a recent frame drew,
		// turned into points on the centre ray by unproject.
		GlobalIlluminationView PlaceGlobalIllumination(const Vec3& camera, const Vec3& forward,
			const std::function<Vec3(float)>& unproject);
		// Tells the probes where the frame's light changed since the last (G6): everywhere when the sun or the sky did,
		// near each local light that appeared, moved, changed or went.
		void ForgetChangedLight(const FrameUniformData& frameData, std::span<const LocalLight> lights);
		void RecordVoxelize(const VulkanRenderGraph::PassContext& context) const;
		void RecordVoxelView(const VulkanRenderGraph::PassContext& context) const;
		void RecordProbes(const VulkanRenderGraph::PassContext& context) const;
		// A pass on the view's surfaces (VulkanProbes::SurfacePass): the probes' light (G3) and the reflections (G5) at
		// ambient occlusion's size, or the screen probes and their filter over the probes' tiles (GI-G step 6).
		void RecordSurfacePass(const VulkanRenderGraph::PassContext& context, VulkanProbes::SurfacePass pass) const;
		// Whether the frame lights its surfaces from the probes (G3): it keeps probe grids and has the depth prepass the
		// light pass reads, unless the view shows the scene without GI.
		bool LightsFromProbes(RenderView view) const noexcept
		{
			return UsesDepthPrepass(view) && view != RenderView::WithoutGlobalIllumination && GetProbeBudget(view)[0] != 0;
		}
		// Whether the view's scene image holds the scene's light, as the camera sees it, so that a later frame's rays may
		// take it for the light of what they hit: the shaded scene, with or without the probe views' spheres over it, and
		// the scene without GI, whose light lacks only the bounce for the one frame after switching back. The debug views
		// hold other values there.
		static bool ShowsLight(RenderView view) noexcept
		{
			return view == RenderView::Shaded || ShadesLikeShaded(view);
		}
		// Whether it gathers GI through screen probes (GI-G step 6): the tier places them and the probes light the surfaces.
		bool Gathers(RenderView view) const noexcept
		{
			return m_Quality.ScreenProbeTile != 0 && LightsFromProbes(view);
		}
		// Whether it traces glossy reflections (G5): the tier has them or a view of GI's parts shows them, and the probes
		// light the surfaces.
		bool Reflects(RenderView view) const noexcept
		{
			return (m_Quality.Reflections || view == RenderView::Reflections || view == RenderView::Indirect) &&
				LightsFromProbes(view);
		}
		// The shaded variant whose reads the view's frames use.
		ShadedVariant GetShadedVariant(RenderView view) const noexcept
		{
			return GetDebugView(view) != VulkanFrameDebugView::None ? ShadedVariant::DebugViews :
				LightsFromProbes(view) ? ShadedVariant::GlobalIllumination : ShadedVariant::Sky;
		}
		// Whether a mesh range draws with its material's own shader: it names one, and its scene pipeline was built.
		bool UsesMaterialShader(const DrawPipelineKey& key) const noexcept;
		// The key's material-shader entry of table, or fallback where that material has none.
		static const VulkanColorPipeline* MaterialEntry(const MaterialTable& table,
			const DrawPipelineKey& key, const VulkanColorPipeline* fallback) noexcept;
		const VulkanColorPipeline* CasterFor(const DrawPipelineKey& key) const;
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
		// timedFrame names the frame its GPU times are reported for; 0 leaves it untimed.
		void Record(Frame& frame, std::uint32_t imageIndex, std::int64_t timedFrame);
		void Destroy() noexcept;

		// These owners outlive the renderer and its per-frame buffers.
		const VulkanDevice& m_DeviceOwner;
		const VulkanPhysicalDevice& m_PhysicalDevice;
		VulkanFrameTimeline& m_Timeline;
		VulkanTextureDescriptors& m_Bindless;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkFormat m_OutputFormat = VK_FORMAT_UNDEFINED;
		VkFormat m_DepthFormat = VK_FORMAT_UNDEFINED;
		PipelineSet m_Pipelines;
		std::array<MaterialTable, ShadedVariantCount> m_MaterialPipelines;
		MaterialTable m_MaterialShadows;
		MaterialTable m_MaterialDepths;
		MaterialTable m_MaterialOutlines;
		VkDescriptorSetLayout m_FrameLayout = VK_NULL_HANDLE;
		// Owned by the context; outlive the renderer.
		VulkanGpuScene& m_Scene;
		VulkanSkinning& m_Skinning;
		VulkanDepthRange& m_DepthRange;
		VulkanEnvironment& m_Environment;
		VulkanExposure& m_Exposure;
		VulkanLights& m_Lights;
		VulkanAmbientOcclusion& m_Ambient;
		VulkanBloom& m_Bloom;
		VulkanOutlines& m_Outlines;
		VulkanVoxels& m_Voxels;
		VulkanProbes& m_Probes;
		// The local lights and decals each slot's frame lists (V6, V8); none skips the cluster pass.
		std::array<std::uint32_t, VulkanRenderGraph::FrameSlots> m_LightCounts{};
		std::optional<float> m_MeasuredEv100;
		std::optional<VulkanDepthRange::Range> m_DrawnDepth;
		// GI's placement (G5b): the nearest depth drawn and the centre's, followed over frames, in metres along the
		// view's centre ray, and how much the centre counts (PlaceGlobalIllumination).
		float m_GiNearest = 0.0f;
		float m_GiCentre = 0.0f;
		float m_GiCentreWeight = 0.0f;
		// What the last frame's probes were lit by (G6), to find what changed: the sun's direction and light and the sky's
		// light, and each local light's key and the box it reaches, sorted by key.
		struct GiLight
		{
			std::uint64_t Key = 0;
			Vec3 Low;
			Vec3 High;
		};
		std::optional<std::array<Vec4, 3>> m_GiSun;
		std::vector<GiLight> m_GiLights;
		std::vector<GiLight> m_GiLightsNext;
		AntiAliasingSetup m_AntiAliasing;
		VkCommandPool m_CommandPool = VK_NULL_HANDLE;
		VkDescriptorPool m_FramePool = VK_NULL_HANDLE;
		// The view rectangle in the swapchain image (docs/EditorDesign.md, section 3.5), and the size the scene is rendered
		// at, which the tone map scales to that rectangle.
		VkRect2D m_SceneArea{};
		VkExtent2D m_RenderExtent{};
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
		// Frames recorded with the current graph; before the first, its images hold no previous frame.
		std::uint64_t m_GraphFrames = 0;
		// Whether the last frame recorded lit its surfaces from the probes (LightsFromProbes), so that its probes' light
		// is the gather's history, and whether its scene image held the scene's light (ShowsLight), which the traced
		// passes take for what their rays hit.
		bool m_LitLast = false;
		bool m_ShowedLightLast = false;
		// Four shadow cascades in the quarters of one depth image (docs/VisualQualityDesign.md, T8).
		VulkanRenderGraph::ImageId m_ShadowAtlas = 0;
		// The local lights' shadow tiles (V6b).
		VulkanRenderGraph::ImageId m_LocalShadowAtlas = 0;
		// Ambient occlusion, traced and blurred (V7).
		VulkanRenderGraph::ImageId m_AmbientTraced = 0;
		VulkanRenderGraph::ImageId m_AmbientBlurred = 0;
		// The probes' light on the view's surfaces, at ambient occlusion's size (G3).
		VulkanRenderGraph::ImageId m_ProbeLight = 0;
		VulkanRenderGraph::ImageId m_Reflections = 0;
		// The screen probes, four texels each, as traced and as filtered, where the tier gathers (GI-G step 6); 0 where it
		// does not.
		VulkanRenderGraph::ImageId m_ScreenProbes = 0;
		VulkanRenderGraph::ImageId m_FilteredProbes = 0;
		// Bloom's levels, from half the scene's render size down (V8), as many as the tier has.
		std::vector<VulkanRenderGraph::ImageId> m_BloomLevels;
		// Outlines (V8, V10): the outlined meshes' colors and widths with their own depth, each pixel's line, and which
		// tiles have any line.
		VulkanRenderGraph::ImageId m_Outline = 0;
		VulkanRenderGraph::ImageId m_OutlineDepth = 0;
		VulkanRenderGraph::ImageId m_OutlineEdges = 0;
		VulkanRenderGraph::ImageId m_OutlineTiles = 0;
		// Counts recorded frames, so ambient occlusion's noise turns from frame to frame under temporal anti-aliasing.
		mutable std::uint32_t m_AmbientFrame = 0;
		const QualityTier m_Quality;
		// Rows of local shadow tiles the atlas holds: enough for the tier's shadowed lights as point lights.
		std::uint32_t m_LocalShadowRows = 0;
		Recording m_Recording;
		std::array<Frame, VulkanRenderGraph::FrameSlots> m_Frames{};
		// The graph's culling passes, which the frame trace also reports together: the upload and culling pass, and the
		// late list's (docs/CrowdsDesign.md, section 21) where the tier culls by occlusion.
		std::size_t m_PreparePass = 0;
		std::optional<std::size_t> m_OcclusionPass;
		// Reacquiring an image makes its presentation semaphore safe to reuse.
		std::vector<VkSemaphore> m_RenderFinished;
		std::size_t m_FrameIndex = 0;
		std::int64_t m_BlockedNanoseconds = 0;
		// Frames rendered, which turns the reflections' rays (G5).
		std::uint32_t m_FrameCount = 0;
	};
}
