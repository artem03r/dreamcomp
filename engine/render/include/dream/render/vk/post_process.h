// Optional post-processing passes for the Vulkan offscreen renderer (dreamcomp, GPL-2.0):
//   * SSAO: half-resolution hemisphere occlusion with full-res cross-bilateral blur and stencil
//     2D HUD masking, applied to opaque geometry before translucency.
//   * SMAA 1x: Enhanced Subpixel Morphological Antialiasing (MIT iryoku/smaa), applied to the
//     final resolved frame.
// Both subsystems lazy-allocate GPU resources only when first enabled (0 MB VRAM / 0 ms cost off).
#pragma once

#include <cstdint>

#include "dream/render/vk/context.h"
#include "dream/render/vk/resources.h"

#include <vulkan/vulkan.h>

namespace dream::render::vk {

class PostProcess {
public:
    PostProcess() = default;
    ~PostProcess();
    PostProcess(const PostProcess&) = delete;
    PostProcess& operator=(const PostProcess&) = delete;

    bool init(Context& ctx, VkPipelineCache pipeline_cache);
    void set_pipeline_cache(VkPipelineCache cache) noexcept { pipeline_cache_ = cache; }
    // Invalidates cached framebuffers and descriptor sets that reference Offscreen's external
    // colour/depth image views (called on Renderer::set_render_pass / retarget).
    void invalidate_external_views();
    void destroy();

    void set_smaa(bool on) noexcept { smaa_enabled_ = on; }
    bool smaa_enabled() const noexcept { return smaa_enabled_; }
    void set_ssao(bool on) noexcept { ssao_level_ = on ? 1 : 0; }
    void set_ssao_level(int level) noexcept {
        ssao_level_ = level < 0 ? 0 : (level > 3 ? 3 : level);
    }
    int ssao_level() const noexcept { return ssao_level_; }
    bool ssao_enabled() const noexcept { return ssao_level_ > 0; }

    // Total device-local image memory allocated for active SMAA/SSAO targets and LUTs.
    std::uint64_t vram_bytes() const noexcept { return vram_bytes_; }

    // Runs half-res SSAO + full-res cross-bilateral blur directly onto `colour_image`.
    // Expected entry layouts:
    //   colour_image: TRANSFER_SRC_OPTIMAL
    //   depth_image:  DEPTH_STENCIL_ATTACHMENT_OPTIMAL
    // Exit layouts:
    //   colour_image: colour_final_layout (TRANSFER_SRC_OPTIMAL or COLOR_ATTACHMENT_OPTIMAL)
    //   depth_image:  DEPTH_STENCIL_READ_ONLY_OPTIMAL (if depth_has_stencil) else
    //                 SHADER_READ_ONLY_OPTIMAL
    bool run_ssao(VkCommandBuffer cmd, VkImage colour_image, VkImageView colour_view,
                  VkImage depth_image, VkImageView depth_view, VkImageView depth_sample_view,
                  bool depth_has_stencil, VkFormat depth_format, VkExtent2D extent,
                  float bg_depth, bool leave_colour_attachment);

    // Lightweight translucent-only render pass (LOAD_OP_LOAD on colour & depth, exits with
    // colour in TRANSFER_SRC_OPTIMAL) used when SSAO runs without OIT.
    VkRenderPass translucent_pass(VkFormat depth_format);
    VkFramebuffer translucent_fb(VkImageView colour_view, VkImageView depth_view,
                                 VkFormat depth_format, VkExtent2D extent);

    // Runs SMAA 1x on `colour_image`.
    // Expected entry layout: TRANSFER_SRC_OPTIMAL
    // Exit layout:           TRANSFER_SRC_OPTIMAL
    bool run_smaa(VkCommandBuffer cmd, VkImage colour_image, VkImageView colour_view,
                  VkExtent2D extent);

private:
    struct PostImage {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        std::uint64_t bytes = 0;

        bool create(const Context& ctx, VkFormat format, VkExtent2D extent,
                    VkImageUsageFlags usage, VkImageAspectFlags aspect);
        void destroy(VkDevice device);
    };

    bool ensure_smaa_objects();
    bool ensure_smaa_targets(VkCommandBuffer cmd, VkExtent2D extent);
    void destroy_smaa_targets();
    void destroy_smaa_objects();
    bool upload_smaa_luts(VkCommandBuffer cmd);

    bool ensure_ssao_objects(VkFormat depth_format, bool depth_has_stencil);
    bool ensure_ssao_targets(VkExtent2D extent);
    void destroy_ssao_targets();
    void destroy_ssao_objects();

    VkFramebuffer get_cached_fb(VkFramebuffer& slot, VkImageView& cached_view,
                                VkRenderPass pass, VkImageView view, VkExtent2D extent);
    VkFramebuffer get_cached_ssao_apply_fb(VkImageView colour_view, VkImageView depth_view,
                                           VkExtent2D extent);
    void recompute_vram() noexcept;

    Context* ctx_ = nullptr;
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    bool smaa_enabled_ = false;
    int ssao_level_ = 0;  // 0=off, 1=light, 2=medium, 3=high
    std::uint64_t vram_bytes_ = 0;

    // Shared samplers.
    VkSampler linear_sampler_ = VK_NULL_HANDLE;
    VkSampler nearest_sampler_ = VK_NULL_HANDLE;

    // SMAA 1x state (lazy-created).
    bool smaa_objects_ready_ = false;
    bool smaa_failed_ = false;
    bool smaa_luts_uploaded_ = false;
    VkExtent2D smaa_extent_{};
    PostImage smaa_input_;
    PostImage smaa_edges_;
    PostImage smaa_weights_;
    PostImage smaa_area_tex_;
    PostImage smaa_search_tex_;
    HostBuffer smaa_area_stage_;
    HostBuffer smaa_search_stage_;
    bool smaa_input_init_ = false;
    bool smaa_edges_init_ = false;
    bool smaa_weights_init_ = false;

    VkShaderModule smaa_edge_vs_ = VK_NULL_HANDLE;
    VkShaderModule smaa_edge_fs_ = VK_NULL_HANDLE;
    VkShaderModule smaa_weights_vs_ = VK_NULL_HANDLE;
    VkShaderModule smaa_weights_fs_ = VK_NULL_HANDLE;
    VkShaderModule smaa_blend_vs_ = VK_NULL_HANDLE;
    VkShaderModule smaa_blend_fs_ = VK_NULL_HANDLE;

    VkRenderPass smaa_edge_pass_ = VK_NULL_HANDLE;
    VkRenderPass smaa_weights_pass_ = VK_NULL_HANDLE;
    VkRenderPass smaa_blend_pass_ = VK_NULL_HANDLE;

    VkFramebuffer smaa_edge_fb_ = VK_NULL_HANDLE;
    VkFramebuffer smaa_weights_fb_ = VK_NULL_HANDLE;
    VkFramebuffer smaa_blend_fb_ = VK_NULL_HANDLE;
    VkImageView smaa_blend_cached_view_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout smaa_edge_dsl_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout smaa_weights_dsl_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout smaa_blend_dsl_ = VK_NULL_HANDLE;
    VkDescriptorPool smaa_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet smaa_edge_set_ = VK_NULL_HANDLE;
    VkDescriptorSet smaa_weights_set_ = VK_NULL_HANDLE;
    VkDescriptorSet smaa_blend_set_ = VK_NULL_HANDLE;

    VkPipelineLayout smaa_edge_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout smaa_weights_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout smaa_blend_layout_ = VK_NULL_HANDLE;
    VkPipeline smaa_edge_pipe_ = VK_NULL_HANDLE;
    VkPipeline smaa_weights_pipe_ = VK_NULL_HANDLE;
    VkPipeline smaa_blend_pipe_ = VK_NULL_HANDLE;

    // SSAO state (lazy-created).
    bool ssao_objects_ready_ = false;
    bool ssao_failed_ = false;
    VkFormat ssao_depth_format_ = VK_FORMAT_UNDEFINED;
    bool ssao_depth_has_stencil_ = false;
    VkExtent2D ssao_extent_{};
    VkExtent2D ssao_half_extent_{};
    PostImage ssao_raw_;

    VkShaderModule ssao_vs_ = VK_NULL_HANDLE;
    VkShaderModule ssao_fs_ = VK_NULL_HANDLE;
    VkShaderModule ssao_apply_fs_ = VK_NULL_HANDLE;

    VkRenderPass ssao_pass_ = VK_NULL_HANDLE;
    VkRenderPass ssao_apply_pass_ = VK_NULL_HANDLE;
    VkRenderPass translucent_pass_ = VK_NULL_HANDLE;
    VkFormat translucent_depth_format_ = VK_FORMAT_UNDEFINED;

    VkFramebuffer ssao_fb_ = VK_NULL_HANDLE;
    VkFramebuffer ssao_apply_fb_ = VK_NULL_HANDLE;
    VkImageView ssao_apply_cached_colour_ = VK_NULL_HANDLE;
    VkImageView ssao_apply_cached_depth_ = VK_NULL_HANDLE;
    VkFramebuffer translucent_fb_ = VK_NULL_HANDLE;
    VkImageView translucent_cached_colour_ = VK_NULL_HANDLE;
    VkImageView translucent_cached_depth_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout ssao_dsl_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout ssao_apply_dsl_ = VK_NULL_HANDLE;
    VkDescriptorPool ssao_desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet ssao_set_ = VK_NULL_HANDLE;
    VkDescriptorSet ssao_apply_set_ = VK_NULL_HANDLE;
    VkImageView ssao_cached_depth_sample_ = VK_NULL_HANDLE;

    VkPipelineLayout ssao_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout ssao_apply_layout_ = VK_NULL_HANDLE;
    VkPipeline ssao_pipe_ = VK_NULL_HANDLE;
    VkPipeline ssao_apply_pipe_ = VK_NULL_HANDLE;
};

}  // namespace dream::render::vk
