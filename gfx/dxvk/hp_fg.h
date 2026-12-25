// hp_fg.h - frame generation: one made picture between each two of the game's (hp_fg.cpp).
#pragma once
#include "../dxvk/dxvk_device.h"
#include "../dxvk/dxvk_context.h"

namespace dxvk {
  class DxvkSwapchainBlitter;

  class HpFrameGen {
  public:
    virtual ~HpFrameGen() { }
    /// The game's picture goes into the next shared image and the library's input (on the thread that calls Present).
    virtual void record(DxvkContext* ctx, DxvkSwapchainBlitter* blitter, const Rc<DxvkImageView>& src) = 0;
    virtual VkSemaphore waitFor() const = 0;      ///< for the submission of what record() made; may be null
    virtual VkSemaphore done() const = 0;
    /// In place of vkQueuePresentKHR, on the submission thread, right after that submission.
    virtual VkResult present() = 0;
  };

  /// Null: off, not ready yet, or it did not work (the usual way then).
  HpFrameGen* hpFrameGen(const Rc<DxvkDevice>& device, VkExtent2D size);
}
