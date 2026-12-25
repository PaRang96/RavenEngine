#pragma once

#include "Raven/Core/Api.hpp"

#include "Raven/Renderer/ColorVertex.hpp"
#include "Raven/Renderer/SkinVertex.hpp"
#include "Raven/Renderer/DebugLines.hpp"
#include "Raven/Renderer/Overlay.hpp"
#include "Raven/Assets/AssetId.hpp"
#include "Raven/Renderer/MeshHandle.hpp"
#include "Raven/Renderer/MeshLod.hpp"
#include "Raven/Renderer/SceneLighting.hpp"
#include "Raven/Renderer/RenderView.hpp"
#include "Raven/Renderer/RendererConfig.hpp"
#include "Raven/Renderer/TextureDesc.hpp"
#include "Raven/Renderer/TextureHandle.hpp"
#include "Raven/Renderer/CameraView.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace Raven
{
	class Window;
	class VulkanTexture;
	class VulkanMesh;
	class RenderWorld;

	struct VulkanResourceStats
	{
		std::size_t Meshes = 0;
		std::size_t Textures = 0;
		std::size_t ManagedMeshes = 0;
		std::size_t ManagedTextures = 0;
		std::size_t RetiredTextures = 0;
		std::size_t MeshSlots = 0;
		std::size_t TextureSlots = 0;
		// Bindless elements in use per class (B0 contract 8).
		std::size_t BindlessEngine = 0;
		std::size_t BindlessContent = 0;
		// GPU memory through the allocator (FD-24): live allocations, the bytes they use, and the bytes
		// of the blocks holding them.
		std::size_t GpuAllocations = 0;
		std::size_t GpuAllocatedBytes = 0;
		std::size_t GpuBlockBytes = 0;
	};

	class VulkanContext
	{
	public:
		RAVEN_API explicit VulkanContext(const Window& window);
		RAVEN_API VulkanContext(const Window& window, const RendererConfig& config);
		RAVEN_API ~VulkanContext();

		// True when the framebuffer is drawable and a swapchain is ready to render (R7). A minimized
		// window keeps its swapchain and returns false.
		RAVEN_API bool PrepareSwapchain();

		// Null/foreign/expired-context handles resolve to null. Borrow only while this context lives.
		RAVEN_API const VulkanMesh* ResolveMesh(MeshHandle mesh) const noexcept;

		// Managed resources are borrowed only while their owner holds the handle. Release invalidates
		// the handle immediately; submitted GPU work retains the required native resources. A skinned
		// mesh brings joints and weights for every vertex; a mesh with simpler LODs draws them where they look the same.
		RAVEN_API MeshHandle CreateManagedMesh(std::span<const ColorVertex> vertices,
			std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin = {}, const MeshLods& lods = {});
		RAVEN_API TextureHandle CreateManagedTexture(const TextureDesc& description, TextureUse use = TextureUse::Content);
		// A material shader's pipeline (docs/RenderingContentDesign.md, B0 contract 7): returns the key that
		// draws with it, the same for one asset across its reloads. The pipeline is built before the next
		// frame from the engine's lit vertex shader and these fragment words, and rebuilt when revision
		// changes; until it exists, or when it cannot be built, the key draws with the engine's lit pipeline.
		// A material with a vertex offset passes its own vertex program (B0 contract 2); empty uses the engine's.
		RAVEN_API std::uint32_t UseMaterialShader(AssetId shader, std::span<const std::uint32_t> words, std::uint64_t revision,
			std::span<const std::uint32_t> vertexWords = {});
		RAVEN_API const VulkanTexture* ResolveTexture(TextureHandle texture) const noexcept;
		RAVEN_API bool ReleaseMesh(MeshHandle mesh) noexcept;
		RAVEN_API bool ReleaseTexture(TextureHandle texture) noexcept;
		RAVEN_API void CollectResources() noexcept;
		RAVEN_API VulkanResourceStats GetResourceStats() const noexcept;

		// Prepared uploads complete earlier graphics work before these nonthrowing commits.
		// Both handles must be live managed resources in this context. Identity is unchanged.
		RAVEN_API bool SwapMeshContents(MeshHandle left, MeshHandle right) noexcept;
		RAVEN_API bool SwapTextureContents(TextureHandle left, TextureHandle right) noexcept;

		// The quad sprites draw on, which a render world names in Sync (docs/RenderingContentDesign.md, B0
		// contract 4); it lives as long as the context.
		RAVEN_API MeshHandle GetSpriteMesh() const noexcept;

		// Development: recompile every engine shader (vertex, fragment and compute) when it or an
		// include changes, and publish compatible results between frames (docs/HotReloadDesign.md, H2).
		RAVEN_API void WatchShaders();

		// How lit meshes are drawn; debug views need no reload (docs/HotReloadDesign.md, H3).
		// False when the device cannot draw the view (wireframe needs fillModeNonSolid).
		RAVEN_API bool SetRenderView(RenderView view);
		RAVEN_API RenderView GetRenderView() const noexcept;
		RAVEN_API bool IsRenderViewAvailable(RenderView view) const noexcept;
		// The render graph's passes in the order FrameMetrics' GPU pass times follow (docs/VisualQualityDesign.md, T2,
		// T14); empty before the first frame. A settings change or a resize may replace them between frames.
		RAVEN_API std::span<const std::string> GetPassNames() const noexcept;

		// The quality tier, anti-aliasing and render scale (docs/VisualQualityDesign.md, T15, V10). A change applies from
		// the next frame. A new tier or anti-aliasing builds the frame renderer and its render graph again, after the GPU
		// has finished the frames in flight; a change of anti-aliasing also builds its pipelines again. A change of the
		// render scale alone resizes the scene's images in place. Settings this GPU cannot build are given up
		// for the last ones it built, with a warning. Call it between frames.
		RAVEN_API void SetGraphicsSettings(const GraphicsSettings& settings);
		RAVEN_API GraphicsSettings GetGraphicsSettings() const noexcept;

		using CameraViewBuilder = std::function<std::optional<CameraView>(
			std::uint32_t width, std::uint32_t height)>;

		using ViewRect = Raven::ViewRect;

		struct RenderedCameraView
		{
			CameraView Camera;
			// The view rectangle's size, which the camera was built for.
			std::uint32_t Width;
			std::uint32_t Height;
			// Where the view rectangle starts in the drawable.
			std::uint32_t X = 0;
			std::uint32_t Y = 0;

			ViewRect GetRect() const noexcept { return { X, Y, Width, Height }; }
		};

		// The view rectangle (docs/EditorDesign.md, section 3.5): the part of the drawable the scene is drawn into, at
		// its own pixel size; the rest is cleared to black, and the overlay still covers the whole drawable. Empty, or
		// the default, is the whole drawable. A rectangle that reaches past the drawable is cut to it, and one with
		// nothing left inside it is the whole drawable. A change applies from the next frame, building the frame
		// renderer again as a resize does; call it between frames.
		RAVEN_API void SetViewRect(std::optional<ViewRect> rect);
		RAVEN_API std::optional<ViewRect> GetViewRect() const noexcept;

		// Returns the camera, and the view rectangle used to present this frame.
		// Lit meshes and sprites come from world (docs/GpuDrivenDesign.md, G5; docs/RenderingContentDesign.md,
		// B0 contract 4); null draws none, and its mesh handles and textures must belong to this context.
		// Meshes and opaque and cut-out sprites are culled and drawn on the GPU; blended sprites follow,
		// in ascending layer and order, then far-to-near camera depth, with first appearance breaking ties.
		// Debug lines (vertex pairs) are drawn depth-tested against the scene, then those drawn on top; the overlay's screen-space
		// quads are drawn last, after its texture regions are written (docs/UIDesign.md, section 4).
		RAVEN_API std::optional<RenderedCameraView> DrawFrame(const CameraViewBuilder& buildView,
			RenderWorld* world, const SceneLighting& lighting = {},
			const DebugLineSet& debugLines = {}, const OverlayFrame& overlay = {});
		// The element of a texture in the bindless array that overlay quads name; zero (white) when
		// the handle does not resolve.
		RAVEN_API std::uint32_t GetBindlessIndex(TextureHandle texture) const noexcept;
		// The current drawable size in pixels; zero before the first swapchain.
		RAVEN_API std::pair<std::uint32_t, std::uint32_t> GetDrawableSize() const noexcept;

		VulkanContext(const VulkanContext&) = delete;
		VulkanContext& operator=(const VulkanContext&) = delete;

	private:
		// Vulkan owners and their layout stay inside the engine implementation.
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
