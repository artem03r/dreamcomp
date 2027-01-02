// See post_process.h.
#include "dream/render/vk/post_process.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "oit_resolve_vert.h"
#include "smaa_blend_frag.h"
#include "smaa_blend_vert.h"
#include "smaa_edge_frag.h"
#include "smaa_edge_vert.h"
#include "smaa_luts.h"
#include "smaa_weights_frag.h"
#include "smaa_weights_vert.h"
#include "ssao_blur_apply_frag.h"
#include "ssao_frag.h"

namespace dream::render::vk {

namespace {

struct SmaaPush {
    float rt_metrics[4];  // (1/w, 1/h, w, h)
};
static_assert(sizeof(SmaaPush) == 16, "SmaaPush must match SMAA shaders");

struct SsaoPush {
    float full_size[2];
    float inv_full_size[2];
    float inv_half_size[2];
    float bg_depth;
    float intensity;
    float min_ao;
    float radius_scale;
};
static_assert(sizeof(SsaoPush) == 40, "SsaoPush must match SSAO shaders");

VkShaderModule make_module(VkDevice dev, const std::uint32_t* code, std::size_t bytes) {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = bytes;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, nullptr, &m);
    return m;
}

void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                   VkImageLayout old_layout, VkImageLayout new_layout,
                   VkAccessFlags src_access, VkAccessFlags dst_access,
                   VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

VkPipeline make_fullscreen_pipe(VkDevice dev, VkPipelineCache cache, VkShaderModule vs,
                                VkShaderModule fs, VkPipelineLayout layout, VkRenderPass pass,
                                bool multiply_rgb, bool stencil_mask_2d) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    if (stencil_mask_2d) {
        ds.stencilTestEnable = VK_TRUE;
        VkStencilOpState so{};
        so.failOp = VK_STENCIL_OP_KEEP;
        so.passOp = VK_STENCIL_OP_KEEP;
        so.depthFailOp = VK_STENCIL_OP_KEEP;
        so.compareOp = VK_COMPARE_OP_EQUAL;
        so.compareMask = 0x40;
        so.writeMask = 0;
        so.reference = 0;
        ds.front = so;
        ds.back = so;
    }

    VkPipelineColorBlendAttachmentState att{};
    if (multiply_rgb) {
        att.blendEnable = VK_TRUE;
        att.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        att.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        att.colorBlendOp = VK_BLEND_OP_ADD;
        att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        att.alphaBlendOp = VK_BLEND_OP_ADD;
        att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                             VK_COLOR_COMPONENT_B_BIT;
    } else {
        att.blendEnable = VK_FALSE;
        att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    }

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &att;

    const VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy{};
    dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dynamics;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = &ds;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dy;
    gpci.layout = layout;
    gpci.renderPass = pass;

    VkPipeline pipe = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev, cache, 1, &gpci, nullptr, &pipe) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return pipe;
}

VkRenderPass make_color_pass(VkDevice dev, VkFormat format, VkAttachmentLoadOp load_op,
                             VkImageLayout init_layout, VkImageLayout final_layout,
                             VkPipelineStageFlags dst_stage, VkAccessFlags dst_access) {
    VkAttachmentDescription att{};
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = load_op;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = init_layout;
    att.finalLayout = final_layout;

    const VkAttachmentReference cref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;

    VkSubpassDependency dep{};
    dep.srcSubpass = 0;
    dep.dstSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep.dstStageMask = dst_stage;
    dep.dstAccessMask = dst_access;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;

    VkRenderPass pass = VK_NULL_HANDLE;
    if (vkCreateRenderPass(dev, &rpci, nullptr, &pass) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return pass;
}

}  // namespace

bool PostProcess::PostImage::create(const Context& ctx, VkFormat format, VkExtent2D extent,
                                    VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    destroy(ctx.device());
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {extent.width, extent.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device(), &ici, nullptr, &image) != VK_SUCCESS)
        return false;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(ctx.device(), image, &req);
    const std::uint32_t type = find_memory_type(ctx.physical_device(), req.memoryTypeBits,
                                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) {
        destroy(ctx.device());
        return false;
    }
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (vkAllocateMemory(ctx.device(), &mai, nullptr, &memory) != VK_SUCCESS) {
        destroy(ctx.device());
        return false;
    }
    vkBindImageMemory(ctx.device(), image, memory, 0);
    bytes = static_cast<std::uint64_t>(req.size);

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = image;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {aspect, 0, 1, 0, 1};
    if (vkCreateImageView(ctx.device(), &vci, nullptr, &view) != VK_SUCCESS) {
        destroy(ctx.device());
        return false;
    }
    return true;
}

void PostProcess::PostImage::destroy(VkDevice device) {
    if (view) {
        vkDestroyImageView(device, view, nullptr);
        view = VK_NULL_HANDLE;
    }
    if (image) {
        vkDestroyImage(device, image, nullptr);
        image = VK_NULL_HANDLE;
    }
    if (memory) {
        vkFreeMemory(device, memory, nullptr);
        memory = VK_NULL_HANDLE;
    }
    bytes = 0;
}

PostProcess::~PostProcess() {
    destroy();
}

bool PostProcess::init(Context& ctx, VkPipelineCache pipeline_cache) {
    ctx_ = &ctx;
    pipeline_cache_ = pipeline_cache;
    return true;
}

void PostProcess::recompute_vram() noexcept {
    vram_bytes_ = smaa_input_.bytes + smaa_edges_.bytes + smaa_weights_.bytes +
                  smaa_area_tex_.bytes + smaa_search_tex_.bytes + ssao_raw_.bytes;
}

void PostProcess::invalidate_external_views() {
    if (!ctx_ || !ctx_->device())
        return;
    VkDevice dev = ctx_->device();
    if (smaa_blend_fb_) {
        vkDestroyFramebuffer(dev, smaa_blend_fb_, nullptr);
        smaa_blend_fb_ = VK_NULL_HANDLE;
    }
    smaa_blend_cached_view_ = VK_NULL_HANDLE;
    if (ssao_apply_fb_) {
        vkDestroyFramebuffer(dev, ssao_apply_fb_, nullptr);
        ssao_apply_fb_ = VK_NULL_HANDLE;
    }
    ssao_apply_cached_colour_ = VK_NULL_HANDLE;
    ssao_apply_cached_depth_ = VK_NULL_HANDLE;
    if (translucent_fb_) {
        vkDestroyFramebuffer(dev, translucent_fb_, nullptr);
        translucent_fb_ = VK_NULL_HANDLE;
    }
    translucent_cached_colour_ = VK_NULL_HANDLE;
    translucent_cached_depth_ = VK_NULL_HANDLE;
    ssao_cached_depth_sample_ = VK_NULL_HANDLE;
}

void PostProcess::destroy() {
    if (!ctx_ || !ctx_->device())
        return;
    destroy_smaa_objects();
    destroy_ssao_objects();
    VkDevice dev = ctx_->device();
    if (translucent_fb_) {
        vkDestroyFramebuffer(dev, translucent_fb_, nullptr);
        translucent_fb_ = VK_NULL_HANDLE;
    }
    if (translucent_pass_) {
        vkDestroyRenderPass(dev, translucent_pass_, nullptr);
        translucent_pass_ = VK_NULL_HANDLE;
    }
    translucent_depth_format_ = VK_FORMAT_UNDEFINED;
    if (linear_sampler_) {
        vkDestroySampler(dev, linear_sampler_, nullptr);
        linear_sampler_ = VK_NULL_HANDLE;
    }
    if (nearest_sampler_) {
        vkDestroySampler(dev, nearest_sampler_, nullptr);
        nearest_sampler_ = VK_NULL_HANDLE;
    }
    recompute_vram();
    ctx_ = nullptr;
}

VkFramebuffer PostProcess::get_cached_fb(VkFramebuffer& slot, VkImageView& cached_view,
                                         VkRenderPass pass, VkImageView view, VkExtent2D extent) {
    if (slot && cached_view == view)
        return slot;
    if (slot) {
        vkDestroyFramebuffer(ctx_->device(), slot, nullptr);
        slot = VK_NULL_HANDLE;
    }
    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = pass;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &view;
    fbci.width = extent.width;
    fbci.height = extent.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(ctx_->device(), &fbci, nullptr, &slot) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    cached_view = view;
    return slot;
}

VkFramebuffer PostProcess::get_cached_ssao_apply_fb(VkImageView colour_view, VkImageView depth_view,
                                                    VkExtent2D extent) {
    const VkImageView want_depth = ssao_depth_has_stencil_ ? depth_view : VK_NULL_HANDLE;
    if (ssao_apply_fb_ && ssao_apply_cached_colour_ == colour_view &&
        ssao_apply_cached_depth_ == want_depth) {
        return ssao_apply_fb_;
    }
    if (ssao_apply_fb_) {
        vkDestroyFramebuffer(ctx_->device(), ssao_apply_fb_, nullptr);
        ssao_apply_fb_ = VK_NULL_HANDLE;
    }
    const VkImageView views[2] = {colour_view, depth_view};
    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = ssao_apply_pass_;
    fbci.attachmentCount = ssao_depth_has_stencil_ ? 2u : 1u;
    fbci.pAttachments = views;
    fbci.width = extent.width;
    fbci.height = extent.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(ctx_->device(), &fbci, nullptr, &ssao_apply_fb_) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    ssao_apply_cached_colour_ = colour_view;
    ssao_apply_cached_depth_ = want_depth;
    return ssao_apply_fb_;
}

bool PostProcess::ensure_smaa_objects() {
    if (smaa_objects_ready_)
        return true;
    if (smaa_failed_ || !ctx_ || !ctx_->device())
        return false;
    VkDevice dev = ctx_->device();

    if (!linear_sampler_) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev, &sci, nullptr, &linear_sampler_) != VK_SUCCESS) {
            smaa_failed_ = true;
            return false;
        }
    }
    if (!nearest_sampler_) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_NEAREST;
        sci.minFilter = VK_FILTER_NEAREST;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev, &sci, nullptr, &nearest_sampler_) != VK_SUCCESS) {
            smaa_failed_ = true;
            return false;
        }
    }

    smaa_edge_vs_ = make_module(dev, smaa_edge_vert, sizeof smaa_edge_vert);
    smaa_edge_fs_ = make_module(dev, smaa_edge_frag, sizeof smaa_edge_frag);
    smaa_weights_vs_ = make_module(dev, smaa_weights_vert, sizeof smaa_weights_vert);
    smaa_weights_fs_ = make_module(dev, smaa_weights_frag, sizeof smaa_weights_frag);
    smaa_blend_vs_ = make_module(dev, smaa_blend_vert, sizeof smaa_blend_vert);
    smaa_blend_fs_ = make_module(dev, smaa_blend_frag, sizeof smaa_blend_frag);
    if (!smaa_edge_vs_ || !smaa_edge_fs_ || !smaa_weights_vs_ || !smaa_weights_fs_ ||
        !smaa_blend_vs_ || !smaa_blend_fs_) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }

    smaa_edge_pass_ =
        make_color_pass(dev, VK_FORMAT_R8G8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    smaa_weights_pass_ =
        make_color_pass(dev, VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_CLEAR,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    smaa_blend_pass_ =
        make_color_pass(dev, VK_FORMAT_R8G8B8A8_UNORM, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    if (!smaa_edge_pass_ || !smaa_weights_pass_ || !smaa_blend_pass_) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }

    auto make_dsl = [&](std::uint32_t count) {
        std::array<VkDescriptorSetLayoutBinding, 3> b{};
        for (std::uint32_t i = 0; i < count; ++i) {
            b[i].binding = i;
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.bindingCount = count;
        ci.pBindings = b.data();
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        vkCreateDescriptorSetLayout(dev, &ci, nullptr, &dsl);
        return dsl;
    };
    smaa_edge_dsl_ = make_dsl(1);
    smaa_weights_dsl_ = make_dsl(3);
    smaa_blend_dsl_ = make_dsl(2);
    if (!smaa_edge_dsl_ || !smaa_weights_dsl_ || !smaa_blend_dsl_) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }

    const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6};
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 3;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(dev, &dpci, nullptr, &smaa_desc_pool_) != VK_SUCCESS) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }
    const VkDescriptorSetLayout dsls[3] = {smaa_edge_dsl_, smaa_weights_dsl_, smaa_blend_dsl_};
    VkDescriptorSet sets[3]{};
    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = smaa_desc_pool_;
    dsai.descriptorSetCount = 3;
    dsai.pSetLayouts = dsls;
    if (vkAllocateDescriptorSets(dev, &dsai, sets) != VK_SUCCESS) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }
    smaa_edge_set_ = sets[0];
    smaa_weights_set_ = sets[1];
    smaa_blend_set_ = sets[2];

    auto make_pl = [&](VkDescriptorSetLayout dsl) {
        VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(SmaaPush)};
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pr;
        VkPipelineLayout pl = VK_NULL_HANDLE;
        vkCreatePipelineLayout(dev, &plci, nullptr, &pl);
        return pl;
    };
    smaa_edge_layout_ = make_pl(smaa_edge_dsl_);
    smaa_weights_layout_ = make_pl(smaa_weights_dsl_);
    smaa_blend_layout_ = make_pl(smaa_blend_dsl_);
    if (!smaa_edge_layout_ || !smaa_weights_layout_ || !smaa_blend_layout_) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }

    smaa_edge_pipe_ = make_fullscreen_pipe(dev, pipeline_cache_, smaa_edge_vs_, smaa_edge_fs_,
                                           smaa_edge_layout_, smaa_edge_pass_, false, false);
    smaa_weights_pipe_ =
        make_fullscreen_pipe(dev, pipeline_cache_, smaa_weights_vs_, smaa_weights_fs_,
                             smaa_weights_layout_, smaa_weights_pass_, false, false);
    smaa_blend_pipe_ = make_fullscreen_pipe(dev, pipeline_cache_, smaa_blend_vs_, smaa_blend_fs_,
                                            smaa_blend_layout_, smaa_blend_pass_, false, false);
    if (!smaa_edge_pipe_ || !smaa_weights_pipe_ || !smaa_blend_pipe_) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }

    if (!smaa_area_tex_.create(*ctx_, VK_FORMAT_R8G8_UNORM, {kSmaaAreaTexWidth, kSmaaAreaTexHeight},
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT) ||
        !smaa_search_tex_.create(*ctx_, VK_FORMAT_R8_UNORM,
                                 {kSmaaSearchTexWidth, kSmaaSearchTexHeight},
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                 VK_IMAGE_ASPECT_COLOR_BIT)) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }
    if (!smaa_area_stage_.ensure(*ctx_, sizeof kSmaaAreaTex, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
        !smaa_search_stage_.ensure(*ctx_, sizeof kSmaaSearchTex,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        destroy_smaa_objects();
        smaa_failed_ = true;
        return false;
    }
    smaa_area_stage_.write(kSmaaAreaTex, sizeof kSmaaAreaTex);
    smaa_search_stage_.write(kSmaaSearchTex, sizeof kSmaaSearchTex);

    smaa_luts_uploaded_ = false;
    smaa_objects_ready_ = true;
    recompute_vram();
    return true;
}

bool PostProcess::upload_smaa_luts(VkCommandBuffer cmd) {
    if (smaa_luts_uploaded_)
        return true;

    image_barrier(cmd, smaa_area_tex_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    image_barrier(cmd, smaa_search_tex_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkBufferImageCopy area_copy{};
    area_copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    area_copy.imageExtent = {kSmaaAreaTexWidth, kSmaaAreaTexHeight, 1};
    vkCmdCopyBufferToImage(cmd, smaa_area_stage_.handle(), smaa_area_tex_.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &area_copy);

    VkBufferImageCopy search_copy{};
    search_copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    search_copy.imageExtent = {kSmaaSearchTexWidth, kSmaaSearchTexHeight, 1};
    vkCmdCopyBufferToImage(cmd, smaa_search_stage_.handle(), smaa_search_tex_.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &search_copy);

    image_barrier(cmd, smaa_area_tex_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    image_barrier(cmd, smaa_search_tex_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

    smaa_luts_uploaded_ = true;
    return true;
}

bool PostProcess::ensure_smaa_targets(VkCommandBuffer cmd, VkExtent2D extent) {
    if (extent.width == 0 || extent.height == 0)
        return false;
    if (smaa_extent_.width == extent.width && smaa_extent_.height == extent.height &&
        smaa_input_.image && smaa_edges_.image && smaa_weights_.image && smaa_edge_fb_ &&
        smaa_weights_fb_) {
        upload_smaa_luts(cmd);
        return true;
    }

    VkDevice dev = ctx_->device();
    vkDeviceWaitIdle(dev);
    destroy_smaa_targets();

    if (!smaa_input_.create(*ctx_, VK_FORMAT_R8G8B8A8_UNORM, extent,
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT) ||
        !smaa_edges_.create(*ctx_, VK_FORMAT_R8G8_UNORM, extent,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT) ||
        !smaa_weights_.create(*ctx_, VK_FORMAT_R8G8B8A8_UNORM, extent,
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                              VK_IMAGE_ASPECT_COLOR_BIT)) {
        destroy_smaa_targets();
        recompute_vram();
        return false;
    }

    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = smaa_edge_pass_;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &smaa_edges_.view;
    fbci.width = extent.width;
    fbci.height = extent.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(dev, &fbci, nullptr, &smaa_edge_fb_) != VK_SUCCESS) {
        destroy_smaa_targets();
        recompute_vram();
        return false;
    }
    fbci.renderPass = smaa_weights_pass_;
    fbci.pAttachments = &smaa_weights_.view;
    if (vkCreateFramebuffer(dev, &fbci, nullptr, &smaa_weights_fb_) != VK_SUCCESS) {
        destroy_smaa_targets();
        recompute_vram();
        return false;
    }

    const VkDescriptorImageInfo input_info{linear_sampler_, smaa_input_.view,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo edges_info{linear_sampler_, smaa_edges_.view,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo area_info{linear_sampler_, smaa_area_tex_.view,
                                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo search_info{nearest_sampler_, smaa_search_tex_.view,
                                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo weights_info{linear_sampler_, smaa_weights_.view,
                                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

    const VkWriteDescriptorSet writes[6] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, smaa_edge_set_, 0, 0, 1,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &input_info, nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, smaa_weights_set_, 0, 0, 1,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &edges_info, nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, smaa_weights_set_, 1, 0, 1,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &area_info, nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, smaa_weights_set_, 2, 0, 1,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &search_info, nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, smaa_blend_set_, 0, 0, 1,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &input_info, nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, smaa_blend_set_, 1, 0, 1,
         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &weights_info, nullptr, nullptr},
    };
    vkUpdateDescriptorSets(dev, 6, writes, 0, nullptr);

    smaa_extent_ = extent;
    smaa_input_init_ = false;
    smaa_edges_init_ = false;
    smaa_weights_init_ = false;
    upload_smaa_luts(cmd);
    recompute_vram();
    return true;
}

void PostProcess::destroy_smaa_targets() {
    if (!ctx_ || !ctx_->device())
        return;
    VkDevice dev = ctx_->device();
    if (smaa_edge_fb_) {
        vkDestroyFramebuffer(dev, smaa_edge_fb_, nullptr);
        smaa_edge_fb_ = VK_NULL_HANDLE;
    }
    if (smaa_weights_fb_) {
        vkDestroyFramebuffer(dev, smaa_weights_fb_, nullptr);
        smaa_weights_fb_ = VK_NULL_HANDLE;
    }
    if (smaa_blend_fb_) {
        vkDestroyFramebuffer(dev, smaa_blend_fb_, nullptr);
        smaa_blend_fb_ = VK_NULL_HANDLE;
    }
    smaa_blend_cached_view_ = VK_NULL_HANDLE;
    smaa_input_.destroy(dev);
    smaa_edges_.destroy(dev);
    smaa_weights_.destroy(dev);
    smaa_extent_ = {};
    smaa_input_init_ = smaa_edges_init_ = smaa_weights_init_ = false;
    recompute_vram();
}

void PostProcess::destroy_smaa_objects() {
    if (!ctx_ || !ctx_->device())
        return;
    VkDevice dev = ctx_->device();
    destroy_smaa_targets();
    smaa_area_tex_.destroy(dev);
    smaa_search_tex_.destroy(dev);
    smaa_area_stage_.destroy();
    smaa_search_stage_.destroy();
    smaa_luts_uploaded_ = false;
    auto dp = [&](VkPipeline& p) {
        if (p) {
            vkDestroyPipeline(dev, p, nullptr);
            p = VK_NULL_HANDLE;
        }
    };
    dp(smaa_edge_pipe_);
    dp(smaa_weights_pipe_);
    dp(smaa_blend_pipe_);
    auto dpl = [&](VkPipelineLayout& l) {
        if (l) {
            vkDestroyPipelineLayout(dev, l, nullptr);
            l = VK_NULL_HANDLE;
        }
    };
    dpl(smaa_edge_layout_);
    dpl(smaa_weights_layout_);
    dpl(smaa_blend_layout_);
    if (smaa_desc_pool_) {
        vkDestroyDescriptorPool(dev, smaa_desc_pool_, nullptr);
        smaa_desc_pool_ = VK_NULL_HANDLE;
    }
    smaa_edge_set_ = smaa_weights_set_ = smaa_blend_set_ = VK_NULL_HANDLE;
    auto ddsl = [&](VkDescriptorSetLayout& l) {
        if (l) {
            vkDestroyDescriptorSetLayout(dev, l, nullptr);
            l = VK_NULL_HANDLE;
        }
    };
    ddsl(smaa_edge_dsl_);
    ddsl(smaa_weights_dsl_);
    ddsl(smaa_blend_dsl_);
    auto drp = [&](VkRenderPass& r) {
        if (r) {
            vkDestroyRenderPass(dev, r, nullptr);
            r = VK_NULL_HANDLE;
        }
    };
    drp(smaa_edge_pass_);
    drp(smaa_weights_pass_);
    drp(smaa_blend_pass_);
    auto dsm = [&](VkShaderModule& m) {
        if (m) {
            vkDestroyShaderModule(dev, m, nullptr);
            m = VK_NULL_HANDLE;
        }
    };
    dsm(smaa_edge_vs_);
    dsm(smaa_edge_fs_);
    dsm(smaa_weights_vs_);
    dsm(smaa_weights_fs_);
    dsm(smaa_blend_vs_);
    dsm(smaa_blend_fs_);
    smaa_objects_ready_ = false;
    smaa_failed_ = false;
    recompute_vram();
}

bool PostProcess::run_smaa(VkCommandBuffer cmd, VkImage colour_image, VkImageView colour_view,
                           VkExtent2D extent) {
    if (!smaa_enabled_ || !ensure_smaa_objects() || !ensure_smaa_targets(cmd, extent))
        return false;

    VkFramebuffer blend_fb =
        get_cached_fb(smaa_blend_fb_, smaa_blend_cached_view_, smaa_blend_pass_, colour_view, extent);
    if (!blend_fb)
        return false;

    // Copy resolved colour (TRANSFER_SRC_OPTIMAL) -> smaa_input_.
    image_barrier(cmd, smaa_input_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  smaa_input_init_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                   : VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  smaa_input_init_ ? VK_ACCESS_SHADER_READ_BIT : 0u,
                  VK_ACCESS_TRANSFER_WRITE_BIT,
                  smaa_input_init_ ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                   : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.extent = {extent.width, extent.height, 1};
    vkCmdCopyImage(cmd, colour_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, smaa_input_.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    image_barrier(cmd, smaa_input_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    smaa_input_init_ = true;

    const SmaaPush push{{1.0f / static_cast<float>(extent.width),
                         1.0f / static_cast<float>(extent.height),
                         static_cast<float>(extent.width), static_cast<float>(extent.height)}};
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                              static_cast<float>(extent.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent};
    const VkClearValue clear_zero{{{0.0f, 0.0f, 0.0f, 0.0f}}};

    // Pass 1: Color edge detection -> smaa_edges_.
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = smaa_edge_pass_;
    bi.framebuffer = smaa_edge_fb_;
    bi.renderArea.extent = extent;
    bi.clearValueCount = 1;
    bi.pClearValues = &clear_zero;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, smaa_edge_pipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, smaa_edge_layout_, 0, 1,
                            &smaa_edge_set_, 0, nullptr);
    vkCmdPushConstants(cmd, smaa_edge_layout_,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push,
                       &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    smaa_edges_init_ = true;

    // Pass 2: Blending weight calculation -> smaa_weights_.
    bi.renderPass = smaa_weights_pass_;
    bi.framebuffer = smaa_weights_fb_;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, smaa_weights_pipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, smaa_weights_layout_, 0, 1,
                            &smaa_weights_set_, 0, nullptr);
    vkCmdPushConstants(cmd, smaa_weights_layout_,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push,
                       &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    smaa_weights_init_ = true;

    // Pass 3: Neighborhood blending directly back into colour_image -> TRANSFER_SRC_OPTIMAL.
    // Wait for the copy from colour_image to finish before overwriting it.
    image_barrier(cmd, colour_image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    bi.renderPass = smaa_blend_pass_;
    bi.framebuffer = blend_fb;
    bi.clearValueCount = 0;
    bi.pClearValues = nullptr;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, smaa_blend_pipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, smaa_blend_layout_, 0, 1,
                            &smaa_blend_set_, 0, nullptr);
    vkCmdPushConstants(cmd, smaa_blend_layout_,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push,
                       &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    return true;
}

bool PostProcess::ensure_ssao_objects(VkFormat depth_format, bool depth_has_stencil) {
    if (ssao_objects_ready_ && ssao_depth_format_ == depth_format &&
        ssao_depth_has_stencil_ == depth_has_stencil) {
        return true;
    }
    if (ssao_failed_ || !ctx_ || !ctx_->device())
        return false;
    VkDevice dev = ctx_->device();
    if (ssao_objects_ready_) {
        vkDeviceWaitIdle(dev);
        destroy_ssao_objects();
    }

    if (!linear_sampler_) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev, &sci, nullptr, &linear_sampler_) != VK_SUCCESS) {
            ssao_failed_ = true;
            return false;
        }
    }
    if (!nearest_sampler_) {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_NEAREST;
        sci.minFilter = VK_FILTER_NEAREST;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(dev, &sci, nullptr, &nearest_sampler_) != VK_SUCCESS) {
            ssao_failed_ = true;
            return false;
        }
    }

    ssao_vs_ = make_module(dev, oit_resolve_vert, sizeof oit_resolve_vert);
    ssao_fs_ = make_module(dev, ssao_frag, sizeof ssao_frag);
    ssao_apply_fs_ = make_module(dev, ssao_blur_apply_frag, sizeof ssao_blur_apply_frag);
    if (!ssao_vs_ || !ssao_fs_ || !ssao_apply_fs_) {
        destroy_ssao_objects();
        ssao_failed_ = true;
        return false;
    }

    ssao_pass_ =
        make_color_pass(dev, VK_FORMAT_R8_UNORM, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    if (!ssao_pass_) {
        destroy_ssao_objects();
        ssao_failed_ = true;
        return false;
    }

    // ssao_apply_pass_: multiplies blurred AO onto colour_ (LOAD_OP_LOAD) with read-only
    // depth/stencil attachment for hardware 2D HUD stencil masking when stencil is available.
    {
        VkAttachmentDescription atts[2]{};
        atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        atts[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        atts[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        atts[1].format = depth_format;
        atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
        atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        atts[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

        const VkAttachmentReference cref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference dref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &cref;
        if (depth_has_stencil)
            sub.pDepthStencilAttachment = &dref;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = depth_has_stencil ? 2u : 1u;
        rpci.pAttachments = atts;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sub;
        if (vkCreateRenderPass(dev, &rpci, nullptr, &ssao_apply_pass_) != VK_SUCCESS) {
            destroy_ssao_objects();
            ssao_failed_ = true;
            return false;
        }
    }

    {
        const VkDescriptorSetLayoutBinding b0{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                              VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.bindingCount = 1;
        dslci.pBindings = &b0;
        if (vkCreateDescriptorSetLayout(dev, &dslci, nullptr, &ssao_dsl_) != VK_SUCCESS) {
            destroy_ssao_objects();
            ssao_failed_ = true;
            return false;
        }
        const VkDescriptorSetLayoutBinding b1[2] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
             nullptr},
            {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
             nullptr},
        };
        dslci.bindingCount = 2;
        dslci.pBindings = b1;
        if (vkCreateDescriptorSetLayout(dev, &dslci, nullptr, &ssao_apply_dsl_) != VK_SUCCESS) {
            destroy_ssao_objects();
            ssao_failed_ = true;
            return false;
        }
    }

    {
        const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3};
        VkDescriptorPoolCreateInfo dpci{};
        dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.maxSets = 2;
        dpci.poolSizeCount = 1;
        dpci.pPoolSizes = &ps;
        if (vkCreateDescriptorPool(dev, &dpci, nullptr, &ssao_desc_pool_) != VK_SUCCESS) {
            destroy_ssao_objects();
            ssao_failed_ = true;
            return false;
        }
        const VkDescriptorSetLayout dsls[2] = {ssao_dsl_, ssao_apply_dsl_};
        VkDescriptorSet sets[2]{};
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = ssao_desc_pool_;
        dsai.descriptorSetCount = 2;
        dsai.pSetLayouts = dsls;
        if (vkAllocateDescriptorSets(dev, &dsai, sets) != VK_SUCCESS) {
            destroy_ssao_objects();
            ssao_failed_ = true;
            return false;
        }
        ssao_set_ = sets[0];
        ssao_apply_set_ = sets[1];
    }

    auto make_pl = [&](VkDescriptorSetLayout dsl) {
        VkPushConstantRange pr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SsaoPush)};
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pr;
        VkPipelineLayout pl = VK_NULL_HANDLE;
        vkCreatePipelineLayout(dev, &plci, nullptr, &pl);
        return pl;
    };
    ssao_layout_ = make_pl(ssao_dsl_);
    ssao_apply_layout_ = make_pl(ssao_apply_dsl_);
    if (!ssao_layout_ || !ssao_apply_layout_) {
        destroy_ssao_objects();
        ssao_failed_ = true;
        return false;
    }

    ssao_pipe_ = make_fullscreen_pipe(dev, pipeline_cache_, ssao_vs_, ssao_fs_, ssao_layout_,
                                      ssao_pass_, false, false);
    ssao_apply_pipe_ = make_fullscreen_pipe(dev, pipeline_cache_, ssao_vs_, ssao_apply_fs_,
                                            ssao_apply_layout_, ssao_apply_pass_, true,
                                            depth_has_stencil);
    if (!ssao_pipe_ || !ssao_apply_pipe_) {
        destroy_ssao_objects();
        ssao_failed_ = true;
        return false;
    }

    ssao_depth_format_ = depth_format;
    ssao_depth_has_stencil_ = depth_has_stencil;
    ssao_cached_depth_sample_ = VK_NULL_HANDLE;
    ssao_objects_ready_ = true;
    return true;
}

bool PostProcess::ensure_ssao_targets(VkExtent2D extent) {
    if (extent.width == 0 || extent.height == 0)
        return false;
    const VkExtent2D half{std::max(1u, extent.width / 2u), std::max(1u, extent.height / 2u)};
    if (ssao_extent_.width == extent.width && ssao_extent_.height == extent.height &&
        ssao_raw_.image && ssao_fb_) {
        return true;
    }
    VkDevice dev = ctx_->device();
    vkDeviceWaitIdle(dev);
    destroy_ssao_targets();

    if (!ssao_raw_.create(*ctx_, VK_FORMAT_R8_UNORM, half,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT)) {
        recompute_vram();
        return false;
    }
    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = ssao_pass_;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &ssao_raw_.view;
    fbci.width = half.width;
    fbci.height = half.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(dev, &fbci, nullptr, &ssao_fb_) != VK_SUCCESS) {
        destroy_ssao_targets();
        recompute_vram();
        return false;
    }

    const VkDescriptorImageInfo ao_info{linear_sampler_, ssao_raw_.view,
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ssao_apply_set_, 0, 0, 1,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ao_info, nullptr, nullptr};
    vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);

    ssao_extent_ = extent;
    ssao_half_extent_ = half;
    ssao_cached_depth_sample_ = VK_NULL_HANDLE;
    recompute_vram();
    return true;
}

void PostProcess::destroy_ssao_targets() {
    if (!ctx_ || !ctx_->device())
        return;
    VkDevice dev = ctx_->device();
    if (ssao_fb_) {
        vkDestroyFramebuffer(dev, ssao_fb_, nullptr);
        ssao_fb_ = VK_NULL_HANDLE;
    }
    if (ssao_apply_fb_) {
        vkDestroyFramebuffer(dev, ssao_apply_fb_, nullptr);
        ssao_apply_fb_ = VK_NULL_HANDLE;
    }
    ssao_apply_cached_colour_ = VK_NULL_HANDLE;
    ssao_apply_cached_depth_ = VK_NULL_HANDLE;
    ssao_cached_depth_sample_ = VK_NULL_HANDLE;
    ssao_raw_.destroy(dev);
    ssao_extent_ = {};
    ssao_half_extent_ = {};
    recompute_vram();
}

void PostProcess::destroy_ssao_objects() {
    if (!ctx_ || !ctx_->device())
        return;
    VkDevice dev = ctx_->device();
    destroy_ssao_targets();
    if (ssao_pipe_) {
        vkDestroyPipeline(dev, ssao_pipe_, nullptr);
        ssao_pipe_ = VK_NULL_HANDLE;
    }
    if (ssao_apply_pipe_) {
        vkDestroyPipeline(dev, ssao_apply_pipe_, nullptr);
        ssao_apply_pipe_ = VK_NULL_HANDLE;
    }
    if (ssao_layout_) {
        vkDestroyPipelineLayout(dev, ssao_layout_, nullptr);
        ssao_layout_ = VK_NULL_HANDLE;
    }
    if (ssao_apply_layout_) {
        vkDestroyPipelineLayout(dev, ssao_apply_layout_, nullptr);
        ssao_apply_layout_ = VK_NULL_HANDLE;
    }
    if (ssao_desc_pool_) {
        vkDestroyDescriptorPool(dev, ssao_desc_pool_, nullptr);
        ssao_desc_pool_ = VK_NULL_HANDLE;
    }
    ssao_set_ = ssao_apply_set_ = VK_NULL_HANDLE;
    if (ssao_dsl_) {
        vkDestroyDescriptorSetLayout(dev, ssao_dsl_, nullptr);
        ssao_dsl_ = VK_NULL_HANDLE;
    }
    if (ssao_apply_dsl_) {
        vkDestroyDescriptorSetLayout(dev, ssao_apply_dsl_, nullptr);
        ssao_apply_dsl_ = VK_NULL_HANDLE;
    }
    if (ssao_pass_) {
        vkDestroyRenderPass(dev, ssao_pass_, nullptr);
        ssao_pass_ = VK_NULL_HANDLE;
    }
    if (ssao_apply_pass_) {
        vkDestroyRenderPass(dev, ssao_apply_pass_, nullptr);
        ssao_apply_pass_ = VK_NULL_HANDLE;
    }
    if (ssao_vs_) {
        vkDestroyShaderModule(dev, ssao_vs_, nullptr);
        ssao_vs_ = VK_NULL_HANDLE;
    }
    if (ssao_fs_) {
        vkDestroyShaderModule(dev, ssao_fs_, nullptr);
        ssao_fs_ = VK_NULL_HANDLE;
    }
    if (ssao_apply_fs_) {
        vkDestroyShaderModule(dev, ssao_apply_fs_, nullptr);
        ssao_apply_fs_ = VK_NULL_HANDLE;
    }
    ssao_depth_format_ = VK_FORMAT_UNDEFINED;
    ssao_depth_has_stencil_ = false;
    ssao_objects_ready_ = false;
    ssao_failed_ = false;
    recompute_vram();
}

VkRenderPass PostProcess::translucent_pass(VkFormat depth_format) {
    if (!ctx_ || !ctx_->device() || depth_format == VK_FORMAT_UNDEFINED)
        return VK_NULL_HANDLE;
    if (translucent_pass_ && translucent_depth_format_ == depth_format)
        return translucent_pass_;
    VkDevice dev = ctx_->device();
    if (translucent_fb_) {
        vkDestroyFramebuffer(dev, translucent_fb_, nullptr);
        translucent_fb_ = VK_NULL_HANDLE;
    }
    if (translucent_pass_) {
        vkDestroyRenderPass(dev, translucent_pass_, nullptr);
        translucent_pass_ = VK_NULL_HANDLE;
    }
    translucent_cached_colour_ = VK_NULL_HANDLE;
    translucent_cached_depth_ = VK_NULL_HANDLE;

    VkAttachmentDescription atts[2]{};
    atts[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    atts[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

    atts[1].format = depth_format;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    const VkAttachmentReference cref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference dref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    sub.pDepthStencilAttachment = &dref;

    VkSubpassDependency after{};
    after.srcSubpass = 0;
    after.dstSubpass = VK_SUBPASS_EXTERNAL;
    after.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    after.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    after.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    after.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 2;
    rpci.pAttachments = atts;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &after;
    if (vkCreateRenderPass(dev, &rpci, nullptr, &translucent_pass_) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    translucent_depth_format_ = depth_format;
    return translucent_pass_;
}

VkFramebuffer PostProcess::translucent_fb(VkImageView colour_view, VkImageView depth_view,
                                          VkFormat depth_format, VkExtent2D extent) {
    VkRenderPass pass = translucent_pass(depth_format);
    if (!pass)
        return VK_NULL_HANDLE;
    if (translucent_fb_ && translucent_cached_colour_ == colour_view &&
        translucent_cached_depth_ == depth_view) {
        return translucent_fb_;
    }
    if (translucent_fb_) {
        vkDestroyFramebuffer(ctx_->device(), translucent_fb_, nullptr);
        translucent_fb_ = VK_NULL_HANDLE;
    }
    const VkImageView views[2] = {colour_view, depth_view};
    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = pass;
    fbci.attachmentCount = 2;
    fbci.pAttachments = views;
    fbci.width = extent.width;
    fbci.height = extent.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(ctx_->device(), &fbci, nullptr, &translucent_fb_) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    translucent_cached_colour_ = colour_view;
    translucent_cached_depth_ = depth_view;
    return translucent_fb_;
}

bool PostProcess::run_ssao(VkCommandBuffer cmd, VkImage colour_image, VkImageView colour_view,
                           VkImage depth_image, VkImageView depth_view,
                           VkImageView depth_sample_view, bool depth_has_stencil,
                           VkFormat depth_format, VkExtent2D extent, float bg_depth,
                           bool leave_colour_attachment) {
    if (ssao_level_ <= 0 || !depth_sample_view ||
        !ensure_ssao_objects(depth_format, depth_has_stencil) || !ensure_ssao_targets(extent)) {
        return false;
    }
    VkFramebuffer apply_fb = get_cached_ssao_apply_fb(colour_view, depth_view, extent);
    if (!apply_fb)
        return false;

    const VkImageLayout depth_read_layout = depth_has_stencil
                                                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (ssao_cached_depth_sample_ != depth_sample_view) {
        const VkDescriptorImageInfo depth_info{nearest_sampler_, depth_sample_view,
                                               depth_read_layout};
        const VkWriteDescriptorSet writes[2] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ssao_set_, 0, 0, 1,
             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depth_info, nullptr, nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ssao_apply_set_, 1, 0, 1,
             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depth_info, nullptr, nullptr},
        };
        vkUpdateDescriptorSets(ctx_->device(), 2, writes, 0, nullptr);
        ssao_cached_depth_sample_ = depth_sample_view;
    }

    const VkImageAspectFlags depth_aspect =
        static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_DEPTH_BIT |
                                        (depth_has_stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u));
    image_barrier(cmd, depth_image, depth_aspect, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                  depth_read_layout, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                  VK_ACCESS_SHADER_READ_BIT |
                      (depth_has_stencil ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT : 0u),
                  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                      (depth_has_stencil ? (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT)
                                         : 0u));
    image_barrier(cmd, colour_image, VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    // SSAO preset curves (1=Light matches original ON baseline, 2=Medium, 3=High).
    float ao_intensity = 1.30f;
    float ao_min = 0.48f;
    float ao_radius = 1.00f;
    if (ssao_level_ == 2) {
        ao_intensity = 1.85f;
        ao_min = 0.34f;
        ao_radius = 1.25f;
    } else if (ssao_level_ >= 3) {
        ao_intensity = 2.45f;
        ao_min = 0.22f;
        ao_radius = 1.50f;
    }
    const SsaoPush push{
        {static_cast<float>(extent.width), static_cast<float>(extent.height)},
        {1.0f / static_cast<float>(extent.width), 1.0f / static_cast<float>(extent.height)},
        {1.0f / static_cast<float>(ssao_half_extent_.width),
         1.0f / static_cast<float>(ssao_half_extent_.height)},
        bg_depth,
        ao_intensity,
        ao_min,
        ao_radius};

    // Pass 1: half-res SSAO -> ssao_raw_.
    const VkViewport half_vp{0.0f, 0.0f, static_cast<float>(ssao_half_extent_.width),
                             static_cast<float>(ssao_half_extent_.height), 0.0f, 1.0f};
    const VkRect2D half_sc{{0, 0}, ssao_half_extent_};
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = ssao_pass_;
    bi.framebuffer = ssao_fb_;
    bi.renderArea.extent = ssao_half_extent_;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &half_vp);
    vkCmdSetScissor(cmd, 0, 1, &half_sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssao_pipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssao_layout_, 0, 1, &ssao_set_,
                            0, nullptr);
    vkCmdPushConstants(cmd, ssao_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    // Pass 2: full-res cross-bilateral blur & multiplicative apply onto colour_.
    const VkViewport full_vp{0.0f, 0.0f, static_cast<float>(extent.width),
                             static_cast<float>(extent.height), 0.0f, 1.0f};
    const VkRect2D full_sc{{0, 0}, extent};
    bi.renderPass = ssao_apply_pass_;
    bi.framebuffer = apply_fb;
    bi.renderArea.extent = extent;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &full_vp);
    vkCmdSetScissor(cmd, 0, 1, &full_sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssao_apply_pipe_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ssao_apply_layout_, 0, 1,
                            &ssao_apply_set_, 0, nullptr);
    vkCmdPushConstants(cmd, ssao_apply_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push,
                       &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    if (!leave_colour_attachment) {
        image_barrier(cmd, colour_image, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT);
    }
    return true;
}

}  // namespace dream::render::vk
