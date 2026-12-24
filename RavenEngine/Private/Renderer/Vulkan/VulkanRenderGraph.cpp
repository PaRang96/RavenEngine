#include "Renderer/Vulkan/VulkanRenderGraph.hpp"

#include "Renderer/Vulkan/VulkanTextureDescriptors.hpp"

#include <stdexcept>
#include <string>

namespace Raven
{
	namespace
	{
		bool IsDepthFormat(VkFormat format) noexcept
		{
			return format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_D24_UNORM_S8_UINT ||
				format == VK_FORMAT_D32_SFLOAT_S8_UINT;
		}

		constexpr VkPipelineStageFlags2KHR DepthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT_KHR |
			VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT_KHR;
	}

	VulkanRenderGraph::VulkanRenderGraph(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		VulkanTextureDescriptors& bindless, VkExtent2D outputExtent, VkRect2D sceneArea, VkExtent2D renderExtent,
		VkFormat outputFormat, std::span<const VkImage> outputImages, std::span<const VkImageView> outputViews)
		: m_DeviceOwner(device), m_PhysicalDevice(physicalDevice), m_Bindless(bindless), m_Device(device.Get()),
		  m_AreaExtent(sceneArea.extent), m_RenderExtent(renderExtent), m_OutputExtent(outputExtent), m_Origin(sceneArea.offset),
		  m_OutputImages(outputImages.begin(), outputImages.end()), m_OutputViews(outputViews.begin(), outputViews.end())
	{
		if (m_Device == VK_NULL_HANDLE || m_AreaExtent.width == 0 || m_AreaExtent.height == 0 || outputImages.empty() ||
			outputImages.size() != outputViews.size())
			throw std::invalid_argument("A render graph needs a device, an extent and matching output images and views");
		if (m_Origin.x < 0 || m_Origin.y < 0 ||
			static_cast<std::uint64_t>(m_Origin.x) + m_AreaExtent.width > outputExtent.width ||
			static_cast<std::uint64_t>(m_Origin.y) + m_AreaExtent.height > outputExtent.height)
			throw std::invalid_argument("A render graph's scene area lies outside its output");
		if (renderExtent.width == 0 || renderExtent.height == 0 || renderExtent.width > m_AreaExtent.width ||
			renderExtent.height > m_AreaExtent.height)
			throw std::invalid_argument("A render graph's render size is empty or larger than its scene area");
		// Image 0 is the output; it is imported per frame, never created.
		m_Images.emplace_back();
		m_Images.back().Desc = { "Output", outputFormat };
	}

	VulkanRenderGraph::~VulkanRenderGraph()
	{
		Destroy();
	}

	void VulkanRenderGraph::Destroy() noexcept
	{
		for (auto& image : m_Images)
			for (auto& slot : image.Slots)
			{
				for (const auto element : { slot.Bindless, slot.GeneralBindless })
					if (element != 0)
						m_Bindless.ReleaseElement(element);
				if (slot.View != VK_NULL_HANDLE)
					vkDestroyImageView(m_Device, slot.View, nullptr);
				if (slot.Image != VK_NULL_HANDLE)
					m_DeviceOwner.GetMemory().DestroyImage(slot.Image, slot.Allocation);
				slot = {};
			}
		if (m_Timestamps != VK_NULL_HANDLE)
			vkDestroyQueryPool(m_Device, m_Timestamps, nullptr);
		m_Timestamps = VK_NULL_HANDLE;
	}

	VulkanRenderGraph::ImageId VulkanRenderGraph::AddImage(ImageDesc desc)
	{
		if (m_Compiled)
			throw std::logic_error("Render graph images are declared before Compile");
		if (desc.Format == VK_FORMAT_UNDEFINED)
			throw std::invalid_argument("Render graph image '" + desc.Name + "' needs a format");
		if ((desc.Extent.width == 0) != (desc.Extent.height == 0))
			throw std::invalid_argument("Render graph image '" + desc.Name + "' needs both sizes or neither");
		if (desc.Divisor == 0)
			throw std::invalid_argument("Render graph image '" + desc.Name + "' needs a divisor of at least 1");
		if (desc.Extent.width == 0)
			desc.Extent = { (m_RenderExtent.width + desc.Divisor - 1) / desc.Divisor,
				(m_RenderExtent.height + desc.Divisor - 1) / desc.Divisor };
		Image image;
		image.Depth = IsDepthFormat(desc.Format);
		image.Desc = std::move(desc);
		m_Images.push_back(std::move(image));
		return static_cast<ImageId>(m_Images.size() - 1);
	}

	void VulkanRenderGraph::AddPass(PassDesc pass)
	{
		if (m_Compiled)
			throw std::logic_error("Render graph passes are declared before Compile");
		std::optional<VkExtent2D> extent;
		bool writesOutput = false;
		const auto check = [this, &pass](ImageId image)
		{
			if (image >= m_Images.size())
				throw std::invalid_argument("Render graph pass '" + pass.Name + "' uses an undeclared image");
		};
		const auto attach = [this, &pass, &extent, &writesOutput](ImageId image)
		{
			writesOutput = writesOutput || image == Output;
			const auto size = image == Output ? m_OutputExtent : m_Images[image].Desc.Extent;
			if (extent && (extent->width != size.width || extent->height != size.height))
				throw std::invalid_argument("Render graph pass '" + pass.Name + "' has attachments of different sizes");
			extent = size;
		};
		for (const auto& color : pass.Colors)
		{
			check(color.Image);
			if (m_Images[color.Image].Depth)
				throw std::invalid_argument("Render graph pass '" + pass.Name + "' uses a depth image as a color attachment");
			m_Images[color.Image].Usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			attach(color.Image);
		}
		if (pass.Depth)
		{
			check(pass.Depth->Image);
			if (!m_Images[pass.Depth->Image].Depth)
				throw std::invalid_argument("Render graph pass '" + pass.Name + "' uses a color image as its depth attachment");
			m_Images[pass.Depth->Image].Usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
			attach(pass.Depth->Image);
		}
		for (const auto& [image, read] : pass.Reads)
		{
			check(image);
			if (image == Output)
				throw std::invalid_argument("Render graph pass '" + pass.Name + "' cannot read the output image");
			const bool previous = read == RenderImageRead::FragmentPrevious || read == RenderImageRead::ComputePrevious;
			if (previous && m_Images[image].Desc.Shared)
				throw std::invalid_argument("Render graph pass '" + pass.Name + "' reads the previous frame's copy of '" +
					m_Images[image].Desc.Name + "', which is shared by every frame");
			m_Images[image].Usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
		}
		for (const auto image : pass.ComputeWrites)
		{
			check(image);
			if (image == Output || m_Images[image].Depth || !pass.Colors.empty() || pass.Depth)
				throw std::invalid_argument("Render graph pass '" + pass.Name +
					"' writes a storage image, which needs a color image and a pass without attachments");
			m_Images[image].Usage |= VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		}
		if (!pass.Record)
			throw std::invalid_argument("Render graph pass '" + pass.Name + "' records nothing");
		m_PassNames.push_back(pass.Name);
		// A pass that writes the output draws the scene into the scene area.
		m_PassExtents.push_back(writesOutput ? m_AreaExtent : extent.value_or(m_RenderExtent));
		m_PassWritesOutput.push_back(writesOutput);
		m_Passes.push_back(std::move(pass));
	}

	void VulkanRenderGraph::Compile()
	{
		if (m_Compiled)
			throw std::logic_error("The render graph is already compiled");
		try
		{
			for (std::size_t id = 1; id < m_Images.size(); ++id)
			{
				auto& image = m_Images[id];
				if (image.Usage == 0)
					throw std::invalid_argument("Render graph image '" + image.Desc.Name + "' is used by no pass");
				const VkImageAspectFlags aspect = image.Depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
				for (auto& slot : std::span(image.Slots).first(image.Desc.Shared ? 1 : FrameSlots))
				{
					VkImageCreateInfo info{};
					info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
					info.imageType = VK_IMAGE_TYPE_2D;
					info.format = image.Desc.Format;
					info.extent = { image.Desc.Extent.width, image.Desc.Extent.height, 1 };
					info.mipLevels = 1;
					info.arrayLayers = 1;
					info.samples = VK_SAMPLE_COUNT_1_BIT;
					info.tiling = VK_IMAGE_TILING_OPTIMAL;
					info.usage = image.Usage;
					info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
					info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
					// Attachments take their own block (FD-24).
					slot.Image = m_DeviceOwner.GetMemory().CreateImage(info, true, slot.Allocation);
					VkImageViewCreateInfo view{};
					view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
					view.image = slot.Image;
					view.viewType = VK_IMAGE_VIEW_TYPE_2D;
					view.format = image.Desc.Format;
					view.subresourceRange = { aspect, 0, 1, 0, 1 };
					VkImageView created = VK_NULL_HANDLE;
					CheckVulkanResult(vkCreateImageView(m_Device, &view, nullptr, &created), "vkCreateImageView (render graph)");
					slot.View = created;
					if ((image.Usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0)
						slot.Bindless = m_Bindless.BindView(slot.View, image.Depth ?
							VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
					if ((image.Usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0)
						slot.GeneralBindless = m_Bindless.BindView(slot.View, VK_IMAGE_LAYOUT_GENERAL);
				}
			}

			// A depth attachment is stored only when a later pass of the frame uses the same image.
			m_StoreDepth.assign(m_Passes.size(), false);
			for (std::size_t pass = 0; pass < m_Passes.size(); ++pass)
			{
				if (!m_Passes[pass].Depth)
					continue;
				const auto depth = m_Passes[pass].Depth->Image;
				for (std::size_t later = pass + 1; later < m_Passes.size() && !m_StoreDepth[pass]; ++later)
				{
					const auto& next = m_Passes[later];
					if (next.Depth && next.Depth->Image == depth)
						m_StoreDepth[pass] = true;
					for (const auto& [image, read] : next.Reads)
						if (image == depth)
							m_StoreDepth[pass] = true;
				}
			}

			std::uint32_t familyCount = 0;
			vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice.Handle, &familyCount, nullptr);
			std::vector<VkQueueFamilyProperties> families(familyCount);
			vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice.Handle, &familyCount, families.data());
			const auto validBits = families.at(m_PhysicalDevice.QueueFamilies.Graphics.value()).timestampValidBits;
			if (validBits != 0)
			{
				m_TickClock = MakeGpuTickClock(validBits, static_cast<double>(m_PhysicalDevice.Properties.limits.timestampPeriod));
				m_TickScratch.resize(m_Passes.size() + 1);
				VkQueryPoolCreateInfo info{};
				info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
				info.queryType = VK_QUERY_TYPE_TIMESTAMP;
				info.queryCount = static_cast<std::uint32_t>(TimingSets * (m_Passes.size() + 1));
				CheckVulkanResult(vkCreateQueryPool(m_Device, &info, nullptr, &m_Timestamps), "vkCreateQueryPool (render graph)");
			}
		}
		catch (...)
		{
			Destroy();
			throw;
		}
		m_Compiled = true;
	}

	std::uint32_t VulkanRenderGraph::GetBindlessElement(ImageId image, std::size_t slot) const
	{
		const auto& entry = m_Images.at(image);
		return entry.Slots.at(SlotOf(entry, slot)).Bindless;
	}

	std::uint32_t VulkanRenderGraph::GetGeneralBindlessElement(ImageId image, std::size_t slot) const
	{
		const auto& entry = m_Images.at(image);
		return entry.Slots.at(SlotOf(entry, slot)).GeneralBindless;
	}

	VkImageView VulkanRenderGraph::GetView(ImageId image, std::size_t slot) const
	{
		if (!m_Compiled || image == Output)
			throw std::logic_error("Render graph image views exist after Compile, and not for the output");
		const auto& entry = m_Images.at(image);
		return entry.Slots.at(SlotOf(entry, slot)).View;
	}

	VkFormat VulkanRenderGraph::GetFormat(ImageId image) const
	{
		return m_Images.at(image).Desc.Format;
	}

	VkExtent2D VulkanRenderGraph::GetExtent(ImageId image) const
	{
		return image == Output ? m_OutputExtent : m_Images.at(image).Desc.Extent;
	}

	void VulkanRenderGraph::Transition(VkCommandBuffer commands, VkImage image, VkImageAspectFlags aspect,
		ImageState& state, const ImageState& next, bool discard) const
	{
		// A read after reads in the same layout needs no barrier only when the earlier barrier already covers its
		// stages and access: that barrier made the last write visible to exactly those. A read in a new stage (a
		// fragment read after a compute read) gets a same-layout barrier from the earlier readers' stages, which
		// chains through the first barrier's execution dependency and makes the write visible to the new stage
		// too; the state then covers both. Stages and access are kept as separate masks, which is exact while every
		// graph read is a sampled read. Anything involving a write, a discard or a new layout replaces the state.
		const bool sameLayoutReads = state.Layout == next.Layout && !state.Writes && !next.Writes && !discard;
		if (sameLayoutReads && (next.Stages & ~state.Stages) == 0 && (next.Access & ~state.Access) == 0)
			return;
		VkImageMemoryBarrier2KHR barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
		barrier.srcStageMask = state.Stages;
		barrier.srcAccessMask = state.Writes ? state.Access : VK_ACCESS_2_NONE_KHR;
		barrier.dstStageMask = next.Stages;
		barrier.dstAccessMask = next.Access;
		// Contents that the next use overwrites entirely are discarded rather than transitioned.
		barrier.oldLayout = discard ? VK_IMAGE_LAYOUT_UNDEFINED : state.Layout;
		barrier.newLayout = next.Layout;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = image;
		barrier.subresourceRange = { aspect, 0, 1, 0, 1 };
		VkDependencyInfoKHR dependency{};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
		dependency.imageMemoryBarrierCount = 1;
		dependency.pImageMemoryBarriers = &barrier;
		m_DeviceOwner.GetCommands().PipelineBarrier2(commands, &dependency);
		if (sameLayoutReads)
		{
			state.Stages |= next.Stages;
			state.Access |= next.Access;
		}
		else
			state = next;
	}

	void VulkanRenderGraph::Execute(VkCommandBuffer commands, std::size_t slot, std::uint32_t outputImage,
		std::int64_t timedFrame)
	{
		if (!m_Compiled)
			throw std::logic_error("The render graph runs only after Compile");
		if (slot >= FrameSlots || outputImage >= m_OutputImages.size())
			throw std::out_of_range("Render graph slot or output image out of range");
		const bool timed = timedFrame != 0 && m_Timestamps != VK_NULL_HANDLE;
		const auto queries = static_cast<std::uint32_t>(m_Passes.size() + 1);
		const auto firstQuery = static_cast<std::uint32_t>(m_TimingSet) * queries;
		// Each query is reset right after the one before it is written. With one reset for the whole set, KosmicKrisp
		// drops the fifth consecutive timestamp written with no render pass between, which loses the ticks after
		// Environment and Reflections. Vulkan does not promise that this placement helps, so ReadTimings still
		// checks every tick.
		const auto writeTimestamp = [&](VkPipelineStageFlagBits stage, std::uint32_t query)
		{
			vkCmdWriteTimestamp(commands, stage, m_Timestamps, firstQuery + query);
			if (query + 1 < queries)
				vkCmdResetQueryPool(commands, m_Timestamps, firstQuery + query + 1, 1);
		};
		if (timed)
		{
			vkCmdResetQueryPool(commands, m_Timestamps, firstQuery, 1);
			writeTimestamp(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0);
		}

		// The swapchain image arrives undefined; the acquire semaphore is waited at color output.
		ImageState output{ VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR,
			VK_ACCESS_2_NONE_KHR, false };
		bool outputUsed = false;
		const auto& vk = m_DeviceOwner.GetCommands();
		const auto use = [&](ImageId id, const ImageState& next, bool discard, std::size_t imageSlot)
		{
			if (id == Output)
			{
				Transition(commands, m_OutputImages[outputImage], VK_IMAGE_ASPECT_COLOR_BIT, output, next,
					discard || !outputUsed);
				outputUsed = true;
				return;
			}
			auto& image = m_Images[id];
			auto& slotImage = image.Slots[SlotOf(image, imageSlot)];
			Transition(commands, slotImage.Image, image.Depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
				slotImage.State, next, discard);
		};
		const auto view = [&](ImageId id)
		{
			return id == Output ? m_OutputViews[outputImage] : m_Images[id].Slots[SlotOf(m_Images[id], slot)].View;
		};

		for (std::size_t index = 0; index < m_Passes.size(); ++index)
		{
			const auto& pass = m_Passes[index];
			for (const auto& [image, read] : pass.Reads)
			{
				const bool compute = read == RenderImageRead::Compute || read == RenderImageRead::ComputePrevious;
				const bool previous = read == RenderImageRead::FragmentPrevious || read == RenderImageRead::ComputePrevious;
				const auto stages = compute ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR;
				// The previous frame wrote the other slot's copy earlier on the same queue, so a barrier
				// orders this read after it.
				use(image, { m_Images[image].Depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, stages, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR, false }, false,
					previous ? PreviousSlot(slot) : slot);
			}
			// A compute write covers the whole image, so its earlier contents are discarded.
			for (const auto image : pass.ComputeWrites)
				use(image, { VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
					VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR, true }, true, slot);
			// Member scratch: cleared per pass, so the frame path allocates only to grow (docs/CodingRules.md, rule 8).
			auto& colors = m_ColorScratch;
			colors.clear();
			for (const auto& color : pass.Colors)
			{
				use(color.Image, { VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR,
					VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT_KHR | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT_KHR, true },
					color.Load != VK_ATTACHMENT_LOAD_OP_LOAD, slot);
				VkRenderingAttachmentInfoKHR info{};
				info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
				info.imageView = view(color.Image);
				info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				info.loadOp = color.Load;
				info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				info.clearValue = color.Clear;
				colors.push_back(info);
			}
			VkRenderingAttachmentInfoKHR depth{};
			if (pass.Depth)
			{
				const auto layout = pass.DepthReadOnly ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				const auto access = pass.DepthReadOnly ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT_KHR :
					VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT_KHR | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT_KHR;
				use(pass.Depth->Image, { layout, DepthStages, access, !pass.DepthReadOnly },
					pass.Depth->Load != VK_ATTACHMENT_LOAD_OP_LOAD, slot);
				depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
				depth.imageView = view(pass.Depth->Image);
				depth.imageLayout = layout;
				depth.loadOp = pass.Depth->Load;
				depth.storeOp = m_StoreDepth[index] ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
				depth.clearValue = pass.Depth->Clear;
			}

			const auto extent = m_PassExtents[index];
			const bool writesOutput = m_PassWritesOutput[index];
			const PassContext context{ commands, slot, extent, writesOutput ? m_Origin : VkOffset2D{} };
			const bool rendering = !colors.empty() || pass.Depth.has_value();
			if (rendering)
			{
				VkRenderingInfoKHR info{};
				info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
				// The whole output, so its clear reaches outside the scene area.
				info.renderArea.extent = writesOutput ? m_OutputExtent : extent;
				info.layerCount = 1;
				info.colorAttachmentCount = static_cast<std::uint32_t>(colors.size());
				info.pColorAttachments = colors.data();
				info.pDepthAttachment = pass.Depth ? &depth : nullptr;
				vk.BeginRendering(commands, &info);
				const VkViewport viewport{ static_cast<float>(context.Origin.x), static_cast<float>(context.Origin.y),
					static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f };
				const VkRect2D scissor{ context.Origin, extent };
				vkCmdSetViewport(commands, 0, 1, &viewport);
				vkCmdSetScissor(commands, 0, 1, &scissor);
			}
			pass.Record(context);
			if (rendering)
				vk.EndRendering(commands);
			if (timed)
				writeTimestamp(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, static_cast<std::uint32_t>(index) + 1);
		}
		// An untimed frame takes its turn too, so a result never outlives the sets' cycle.
		m_TimedFrames[m_TimingSet] = timed ? timedFrame : 0;
		m_TimingSet = (m_TimingSet + 1) % TimingSets;

		// Presentation waits on the render-finished semaphore, which the submission signals after all
		// commands, so the transition needs no later stage.
		if (outputUsed)
			Transition(commands, m_OutputImages[outputImage], VK_IMAGE_ASPECT_COLOR_BIT, output,
				{ VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_NONE_KHR, VK_ACCESS_2_NONE_KHR, false }, false);
		else
			throw std::logic_error("No render graph pass writes the output image");
	}

	std::optional<VulkanRenderGraph::FrameTime> VulkanRenderGraph::ReadTimings(std::span<double> passes)
	{
		const auto frame = std::exchange(m_TimedFrames[m_TimingSet], 0);
		if (frame == 0)
			return std::nullopt;
		auto& ticks = m_TickScratch;
		const auto queries = static_cast<std::uint32_t>(ticks.size());
		// VK_NOT_READY still writes every availability word, and an unavailable tick counts as not written.
		const auto result = vkGetQueryPoolResults(m_Device, m_Timestamps, static_cast<std::uint32_t>(m_TimingSet) * queries,
			queries, ticks.size() * sizeof(GpuTick), ticks.data(), sizeof(GpuTick),
			VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
		if (result != VK_NOT_READY)
			CheckVulkanResult(result, "vkGetQueryPoolResults (render graph)");
		const auto elapsed = ReadPassTimes(m_TickClock, ticks, passes.first(m_Passes.size()));
		if (!elapsed)
			return std::nullopt;
		return FrameTime{ frame, *elapsed };
	}
}
