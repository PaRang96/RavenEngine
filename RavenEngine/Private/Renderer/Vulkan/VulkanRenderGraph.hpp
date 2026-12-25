#pragma once

#include "Renderer/GpuTicks.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanMemory.hpp"
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Raven
{
	class VulkanTextureDescriptors;

	// How a pass reads an image through the bindless array (docs/VisualQualityDesign.md, T2).
	enum class RenderImageRead : std::uint8_t
	{
		Fragment,
		Compute,
		// The previous frame's copy, from the other slot, in a fragment shader: temporal history
		// (docs/VisualQualityDesign.md, V-C). Its contents are undefined until a frame of the other slot
		// has written it.
		FragmentPrevious,
		// The same in a compute shader: the previous frame's lit image, which reflections reuse (GI G5).
		ComputePrevious,
	};

	// The frame as an ordered list of passes and the images they use (docs/VisualQualityDesign.md, T2).
	// Passes declare their attachments and the images they read; the graph creates the images, begins and
	// ends rendering, places every barrier between passes and frames, and times each pass on the GPU.
	// Images exist once per frame slot, so consecutive frames in flight never wait on each other's
	// images. The graph is built for one output, scene area and render size: the frame renderer that owns it builds
	// another when any of them changes. Pass order is the declaration order; a pass records its own commands.
	class VulkanRenderGraph
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		// One more set of timestamps than frame slots. A set is read just before it is reused, one frame after its
		// frame finished, so no read waits and MoltenVK's late results are not lost: it publishes them after it
		// signals the timeline. Measured there in Hall: 907 of 907 frames delivered, 743 of 1052 without the extra set.
		static constexpr std::size_t TimingSets = FrameSlots + 1;
		using ImageId = std::uint32_t;
		// The swapchain image this frame presents. Passes that write it draw in display space.
		static constexpr ImageId Output = 0;

		struct ImageDesc
		{
			std::string Name;
			VkFormat Format = VK_FORMAT_UNDEFINED;
			// A size of its own, such as a shadow atlas or an image as large as the scene area; zero follows the scene's
			// render size divided by Divisor (rounded up), such as half-resolution ambient occlusion
			// (docs/VisualQualityDesign.md, V7).
			VkExtent2D Extent{};
			std::uint32_t Divisor = 1;
			// One image for every frame slot instead of one per slot, for an image no frame reads after the next
			// has started writing it, such as a shadow atlas written and read within its frame (CQ2-RRES-12). Its
			// layout and last use carry from one frame to the next, so the first use's barrier waits on the previous
			// frame's last one on the queue. It cannot be read as the previous frame's.
			bool Shared = false;
		};

		struct Attachment
		{
			ImageId Image = Output;
			VkAttachmentLoadOp Load = VK_ATTACHMENT_LOAD_OP_CLEAR;
			VkClearValue Clear{};
		};

		struct PassContext
		{
			VkCommandBuffer Commands = VK_NULL_HANDLE;
			std::size_t Slot = 0;
			// The attachments' size; for a pass that writes the output, the scene area's (docs/EditorDesign.md,
			// section 3.5), and for a pass without attachments, the scene's render size.
			VkExtent2D Extent{};
			// Where the scene area starts in the output, for a pass that writes the output: its viewport and scissor
			// cover only the area, and pixel positions there are offset by this. Zero for every other pass.
			VkOffset2D Origin{};
		};
		using Recorder = std::function<void(const PassContext&)>;

		// A timed frame's identity, as Execute was given it, and its GPU time from first timestamp to last.
		struct FrameTime
		{
			std::int64_t Frame = 0;
			double Nanoseconds = 0.0;
		};

		struct PassDesc
		{
			std::string Name;
			// Rendering begins with these when either is set; a pass without attachments records outside
			// rendering (compute, copies).
			std::vector<Attachment> Colors;
			std::optional<Attachment> Depth;
			// Depth is tested but not written.
			bool DepthReadOnly = false;
			std::vector<std::pair<ImageId, RenderImageRead>> Reads;
			Recorder Record;
			// Images a pass without attachments writes whole from a compute shader, as storage images in the
			// general layout (V7); their earlier contents are discarded. The pass may also read them back through
			// GetGeneralBindlessElement, ordering its own dispatches (bloom's chain, V8).
			std::vector<ImageId> ComputeWrites;
		};

		// `sceneArea` is the part of the output the scene is drawn into (the view rectangle, docs/EditorDesign.md,
		// section 3.5): passes that write the output draw the scene there. It lies within `outputExtent`. `renderExtent`
		// is how many pixels the scene is rendered with, at most the area's: images without a size of their own follow it.
		VulkanRenderGraph(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
			VulkanTextureDescriptors& bindless, VkExtent2D outputExtent, VkRect2D sceneArea, VkExtent2D renderExtent,
			VkFormat outputFormat, std::span<const VkImage> outputImages, std::span<const VkImageView> outputViews);
		~VulkanRenderGraph();

		// Declares an image, created once per slot by Compile.
		ImageId AddImage(ImageDesc desc);
		// Every attachment of a pass has the same size.
		void AddPass(PassDesc pass);
		// Creates the declared images, their bindless elements and the timing queries.
		void Compile();

		// The bindless element through which shaders read image in slot; 0 for an image no pass reads.
		std::uint32_t GetBindlessElement(ImageId image, std::size_t slot) const;
		// The bindless element through which the pass that writes image as storage samples it, in the general
		// layout; 0 for an image no pass writes as storage. Only that pass may use it.
		std::uint32_t GetGeneralBindlessElement(ImageId image, std::size_t slot) const;
		// The view of image in slot, for a compute pass's storage-image descriptor; valid after Compile.
		VkImageView GetView(ImageId image, std::size_t slot) const;
		// The slot whose images a frame in slot reads as the previous frame's.
		static constexpr std::size_t PreviousSlot(std::size_t slot) noexcept { return (slot + FrameSlots - 1) % FrameSlots; }
		VkFormat GetFormat(ImageId image) const;
		VkExtent2D GetExtent(ImageId image) const;
		std::span<const std::string> GetPassNames() const noexcept { return m_PassNames; }

		// Records every pass for slot, drawing into swapchain image outputImage and leaving it ready
		// to present. Timestamps every pass boundary unless timedFrame, which names the frame in ReadTimings'
		// result, is 0. A timed frame calls ReadTimings first, or the oldest set's result is lost.
		void Execute(VkCommandBuffer commands, std::size_t slot, std::uint32_t outputImage, std::int64_t timedFrame);
		// After the wait for the frame slot: takes the result of the set the next Execute reuses, without waiting on
		// a query. Fills one entry of passes per pass with its GPU nanoseconds, quiet NaN where the driver gave none.
		// Returns nothing, and the entries then mean nothing, when that frame was not timed or its first or last
		// timestamp was not written.
		std::optional<FrameTime> ReadTimings(std::span<double> passes);

		VulkanRenderGraph(const VulkanRenderGraph&) = delete;
		VulkanRenderGraph& operator=(const VulkanRenderGraph&) = delete;

	private:
		// Writes one timestamp of the set Execute is filling and resets the next query. Each query is reset right after
		// the one before it is written, the first just before its own write. With one reset for the whole set,
		// KosmicKrisp drops the fifth consecutive timestamp written with no render pass between, which loses the ticks
		// after Environment and Reflections. Vulkan does not promise that this placement helps, so ReadTimings still
		// checks every tick.
		void WriteTimestamp(VkCommandBuffer commands, VkPipelineStageFlagBits stage, std::uint32_t query) const;

		// Where an image's last use left it.
		struct ImageState
		{
			VkImageLayout Layout = VK_IMAGE_LAYOUT_UNDEFINED;
			VkPipelineStageFlags2KHR Stages = VK_PIPELINE_STAGE_2_NONE_KHR;
			VkAccessFlags2KHR Access = VK_ACCESS_2_NONE_KHR;
			bool Writes = false;
		};

		struct SlotImage
		{
			VkImage Image = VK_NULL_HANDLE;
			VulkanMemory::Allocation Allocation;
			VkImageView View = VK_NULL_HANDLE;
			std::uint32_t Bindless = 0;
			std::uint32_t GeneralBindless = 0;
			ImageState State;
		};

		struct Image
		{
			ImageDesc Desc;
			VkImageUsageFlags Usage = 0;
			bool Depth = false;
			std::array<SlotImage, FrameSlots> Slots;
		};

		// The slot whose image serves slot: slot 0 for a shared image.
		static std::size_t SlotOf(const Image& image, std::size_t slot) noexcept { return image.Desc.Shared ? 0 : slot; }
		void Transition(VkCommandBuffer commands, VkImage image, VkImageAspectFlags aspect, ImageState& state,
			const ImageState& next, bool discard) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		const VulkanPhysicalDevice& m_PhysicalDevice;
		VulkanTextureDescriptors& m_Bindless;
		VkDevice m_Device = VK_NULL_HANDLE;
		// The scene area's size, and the size the scene is rendered at before it is scaled to the area.
		VkExtent2D m_AreaExtent{};
		VkExtent2D m_RenderExtent{};
		VkExtent2D m_OutputExtent{};
		VkOffset2D m_Origin{};
		std::vector<VkImage> m_OutputImages;
		std::vector<VkImageView> m_OutputViews;
		// Index 0 stands for the output; its slots stay empty.
		std::vector<Image> m_Images;
		std::vector<PassDesc> m_Passes;
		// Per pass: the size its attachments share, and whether it writes the output.
		std::vector<VkExtent2D> m_PassExtents;
		std::vector<bool> m_PassWritesOutput;
		std::vector<std::string> m_PassNames;
		// Per pass: whether a later pass of the frame uses its depth attachment, so the pass stores it.
		std::vector<bool> m_StoreDepth;
		// Scratch kept between frames: one pass's color attachments, and one set's timestamps.
		std::vector<VkRenderingAttachmentInfoKHR> m_ColorScratch;
		std::vector<GpuTick> m_TickScratch;
		bool m_Compiled = false;
		VkQueryPool m_Timestamps = VK_NULL_HANDLE;
		GpuTickClock m_TickClock;
		// The frame each set timed, 0 for none, and the set the next Execute writes.
		std::array<std::int64_t, TimingSets> m_TimedFrames{};
		std::size_t m_TimingSet = 0;
	};
}
