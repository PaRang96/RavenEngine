#pragma once

#include "Raven/Platform/Window.hpp"
#include "Platform/InputBuffer.hpp"

namespace Raven
{
	class CocoaWindow : public Window
	{
	public:
		explicit CocoaWindow(const WindowDesc& desc);
		~CocoaWindow() override;

		CocoaWindow(const CocoaWindow&) = delete;
		CocoaWindow& operator=(const CocoaWindow&) = delete;

		void PollEvents() override;
		bool ShouldClose() const override;
		FramebufferState GetFramebufferState() const override;
		std::vector<const char*> GetRequiredVulkanInstanceExtensions() const override;
		VkSurfaceKHR CreateVulkanSurface(VkInstance instance) const override;
		const InputState& GetInputState() const override;
		float GetContentScale() const override;
		double GetRefreshRate() const override;
		void SetTextInput(const TextInputArea* area) override;
		void CancelComposition() override;
		void SetCursorShape(CursorShape shape) override;

	private:
		// Cocoa types stay in the Objective-C++ implementation.
		void* m_WindowHandle = nullptr;
		InputBuffer m_Input{};
	};
}
