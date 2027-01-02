// Drawing a decoded frame (WP2.3 step 3). Opaque geometry only for now: depth, culling and
// per-vertex colour, no textures and no transparency. The pipeline state that varies per polygon
// (depth compare, depth write, culling) comes from the hardware's own ISP word, so the pipelines
// are cached on exactly the bits that matter.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "dream/render/display_list.h"
#include "dream/render/fog.h"
#include "dream/render/vk/context.h"
#include "dream/render/vk/post_process.h"
#include "dream/render/vk/resources.h"
#include "dream/render/vk/texture_cache.h"

#include <vulkan/vulkan.h>

namespace dream::render::vk {

// What the guest's registers say the frame is, so the projection matches the game's own idea of
// the screen rather than the window.
struct FrameGeometry {
    // The region of the guest's screen to show. Normally the whole 640x480 framebuffer; a
    // bring-up can widen it to see geometry the game places off-screen.
    float left = 0, top = 0;
    float width = 640, height = 480;
    // The punch-through threshold, from the hardware's PT_ALPHA_REF register (PVR + 0x11C).
    float alpha_ref = 1.0f / 255.0f;
    // How much of a shadowed surface's light is left inside a modifier volume: FPU_SHAD_SCALE
    // (PVR + 0x074) bits 0-7 over 256 (dreamcomp).
    float shadow_scale = 0.5f;
    // Translucent auto-sort (the hardware sorts translucent polygons itself): from the region
    // array's PreSort bit or ISP_FEED_CFG bit 0 (dreamcomp). The translucent list then tests
    // depth with GREATER_EQUAL whatever its ISP word says, as Flycast does, so a layer drawn
    // exactly on an opaque surface is not rejected.
    bool autosort = true;
    // Fog registers (dreamcomp): colours, density and the 128-entry table.
    FogSettings fog;
    // Stride width in texels from TEXT_CONTROL (PVR + 0x0E4 bits 4:0 * 32), used by stride
    // textures (TCW.StrideSelect = 1). Zero leaves TSP TexU in charge.
    std::uint32_t stride_width = 0;
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool create(Context& ctx, VkRenderPass render_pass);
    // Points the renderer at the guest's video and palette memory so textures can be decoded.
    void set_memory(const std::uint8_t* vram, std::size_t vram_size,
                    const std::uint32_t* palette_ram, PaletteFormat palette_format);
    TextureCache& textures() noexcept { return textures_; }
    // The render pass new pipelines are built against (dreamcomp). Pipelines already made stay
    // valid for any compatible pass, but the handle passed to create() must not outlive its
    // pass: when the target is rebuilt, hand the renderer the new one, or the next pipeline is
    // created against a destroyed pass (a crash inside the driver).
    void set_render_pass(VkRenderPass pass) noexcept;
    // Persistent pipelines (dreamcomp): loads a Vulkan pipeline cache and the list of pipeline
    // variants earlier runs used from `path`, and creates those variants now, so none is compiled
    // mid-game (a 10-30 ms hitch each on some drivers). destroy() writes both back. Call after
    // create(). A missing, foreign or damaged file only means starting cold.
    void use_pipeline_cache(const std::string& path);
    std::uint32_t prewarmed = 0;
    void destroy();

    // Records the draw commands for one decoded frame. The caller has already begun the render
    // pass and set the viewport and scissor.
    // `upload` is a command buffer outside a render pass, where textures are uploaded; it may be
    // the same buffer as `cmd` provided draw() is called before the render pass begins.
    void draw(VkCommandBuffer cmd, const Frame& frame, const FrameGeometry& geometry,
              VkExtent2D target);
    // Per-pixel translucent OIT (dreamcomp, PowerVR2 autosort): used by Offscreen when
    // fragmentStoresAndAtomics is available, geometry.autosort is true, the translucent list is
    // non-empty, and DREAM_NO_OIT is unset. Falls back cleanly to draw() otherwise.
    bool should_use_oit(const Frame& frame, const FrameGeometry& geometry) const noexcept;
    bool ensure_oit_targets(VkExtent2D target);
    VkRenderPass oit_accum_pass() const noexcept { return oit_accum_pass_; }
    VkRenderPass oit_resolve_pass() const noexcept { return oit_resolve_pass_; }
    void clear_oit(VkCommandBuffer cmd, VkExtent2D target);
    void draw_opaque_and_modvol(VkCommandBuffer cmd, const Frame& frame,
                                const FrameGeometry& geometry, VkExtent2D target);
    void draw_translucent_only(VkCommandBuffer cmd, const Frame& frame,
                               const FrameGeometry& geometry, VkExtent2D target);
    static float compute_ssao_bg_depth(const Frame& frame) noexcept;
    void set_smaa(bool on) noexcept { post_.set_smaa(on); }
    bool smaa_enabled() const noexcept { return post_.smaa_enabled(); }
    void set_ssao(bool on) noexcept { post_.set_ssao(on); }
    void set_ssao_level(int level) noexcept { post_.set_ssao_level(level); }
    int ssao_level() const noexcept { return post_.ssao_level(); }
    bool ssao_enabled() const noexcept { return post_.ssao_enabled(); }
    PostProcess& post_process() noexcept { return post_; }
    const PostProcess& post_process() const noexcept { return post_; }
    std::uint64_t post_vram_bytes() const noexcept { return post_.vram_bytes(); }
    void copy_oit_background(VkCommandBuffer cmd, VkImage color_image, VkImage depth_image,
                             bool depth_has_stencil, VkExtent2D target);
    void draw_oit_translucent(VkCommandBuffer cmd, const Frame& frame,
                              const FrameGeometry& geometry, VkExtent2D target,
                              VkImageView depth_view);
    void barrier_oit_resolve(VkCommandBuffer cmd);
    void draw_oit_resolve(VkCommandBuffer cmd, VkExtent2D target);
    // Decodes and uploads every texture the frame needs. Call outside the render pass.
    void prepare(VkCommandBuffer upload, const Frame& frame, std::uint32_t stride_width = 0);
    // Bring-up aid: draw every list with blending off, to see the geometry a frame contains
    // without transparency hiding any of it.
    bool draw_all_lists = false;

    const std::string& error() const noexcept { return error_; }
    // Diagnostics from the last draw.
    std::uint32_t drawn_polygons = 0, drawn_vertices = 0, pipelines = 0, textured_polygons = 0,
                  blended_polygons = 0, punch_through_polygons = 0, modifier_triangles = 0;

private:
    // The pipeline state a polygon can vary. Packed so it can key the cache.
    struct PipelineKey {
        std::uint32_t depth_mode : 3;  // ISP DepthMode
        std::uint32_t depth_write : 1;
        std::uint32_t cull_mode : 2;  // ISP CullMode
        std::uint32_t src_blend : 3;  // TSP SrcInstr
        std::uint32_t dst_blend : 3;  // TSP DstInstr
        std::uint32_t blend : 1;      // blending on at all (the translucent list)
        std::uint32_t shadow : 1;     // PCW Shadow: modifier volumes darken it (opaque lists)
        std::uint32_t is_2d : 1;      // 2D HUD / sprite / constant-Z mask (stencil bit 6)
        std::uint32_t padding : 17;
        std::uint32_t bits() const noexcept {
            return depth_mode | (depth_write << 3) | (cull_mode << 4) | (src_blend << 6) |
                   (dst_blend << 9) | (blend << 12) | (shadow << 13) | (is_2d << 14);
        }
        bool operator==(const PipelineKey& o) const noexcept { return bits() == o.bits(); }
    };
    struct KeyHash {
        std::size_t operator()(const PipelineKey& k) const noexcept { return k.bits(); }
    };

    VkPipeline pipeline_for(const PipelineKey& key);
    // Modifier volumes (dreamcomp), as Flycast's Vulkan renderer draws them: per volume, the
    // triangles XOR (closed) or OR (open) a stencil bit where they pass the depth test; the last
    // triangle's instruction folds it into "inside" (inclusion) or "outside" (exclusion); then
    // one quad darkens every pixel that is inside and belongs to a shadow-receiving polygon.
    enum class ModVol : std::uint32_t { Xor, Or, Inclusion, Exclusion, Final };
    VkPipeline modvol_pipeline(ModVol mode, std::uint32_t cull);
    void draw_modifier_volumes(VkCommandBuffer cmd, const Frame& frame,
                               const FrameGeometry& geometry, VkBuffer geometry_buffer);
    std::unordered_map<std::uint32_t, VkPipeline> modvol_pipelines_;
    VkShaderModule mv_vs_ = VK_NULL_HANDLE, mv_fs_ = VK_NULL_HANDLE;
    bool stencil_ = false;
    static constexpr unsigned kModvolRing = 4;
    HostBuffer modvol_ring_[kModvolRing];
    unsigned modvol_next_ = 0;
    std::vector<float> modvol_staging_;
    std::vector<ModifierTriangle> modvol_tris_;
    void save_pipeline_cache();
    VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
    std::string pipeline_cache_path_;

    void draw_impl(VkCommandBuffer cmd, const Frame& frame, const FrameGeometry& geometry,
                   VkExtent2D target, bool include_translucent);
    void draw_poly_list(VkCommandBuffer cmd, const Frame& frame, const FrameGeometry& geometry,
                        VkExtent2D target, bool include_opaque, bool include_translucent,
                        VkBuffer buffer);
    bool create_oit_objects();
    void destroy_oit_targets();
    void destroy_oit_objects();
    struct OitBuffer {
        VkBuffer handle = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize capacity = 0;
    };
    bool ensure_oit_buffer(OitBuffer& buf, VkDeviceSize bytes, VkBufferUsageFlags usage);
    void destroy_oit_buffer(OitBuffer& buf);
    VkPipeline oit_accum_pipeline(std::uint32_t cull);
    VkDescriptorSet oit_accum_set_for(VkImageView depth_view);

    bool oit_ready_ = false;
    bool oit_env_disabled_ = false;
    bool oit_bg_initialized_ = false;
    std::uint32_t oit_width_ = 0, oit_height_ = 0, oit_max_nodes_ = 0;
    VkShaderModule oit_accum_fs_ = VK_NULL_HANDLE;
    VkShaderModule oit_resolve_vs_ = VK_NULL_HANDLE;
    VkShaderModule oit_resolve_fs_ = VK_NULL_HANDLE;
    VkRenderPass oit_accum_pass_ = VK_NULL_HANDLE;
    VkRenderPass oit_resolve_pass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout oit_accum_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout oit_resolve_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool oit_desc_pool_ = VK_NULL_HANDLE;
    VkPipelineLayout oit_accum_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout oit_resolve_layout_ = VK_NULL_HANDLE;
    VkPipeline oit_accum_pipelines_[4]{};
    VkPipeline oit_resolve_pipeline_ = VK_NULL_HANDLE;
    VkSampler oit_sampler_ = VK_NULL_HANDLE;
    AttachmentImage oit_bg_image_;
    OitBuffer oit_head_, oit_counter_, oit_nodes_;
    VkDescriptorSet oit_resolve_set_ = VK_NULL_HANDLE;
    static constexpr unsigned kOitDepthSets = 4;
    VkDescriptorSet oit_accum_sets_[kOitDepthSets]{};
    VkImageView oit_depth_views_[kOitDepthSets]{};
    std::uint64_t oit_depth_used_[kOitDepthSets]{};
    std::uint64_t oit_frame_seq_ = 0;
    VkBuffer oit_last_vb_ = VK_NULL_HANDLE;

    Context* ctx_ = nullptr;
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    VkShaderModule vs_ = VK_NULL_HANDLE, fs_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::unordered_map<PipelineKey, VkPipeline, KeyHash> pipelines_;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    TextureCache textures_;
    std::unordered_map<std::uint64_t, VkDescriptorSet> frame_sets_;
    VkDescriptorSet fallback_set_ = VK_NULL_HANDLE;
    static constexpr unsigned kVertexRing = 4;
    HostBuffer vertex_ring_[kVertexRing];
    unsigned ring_next_ = 0;
    std::vector<float> staging_;  // vertex data in the shader's layout
    PostProcess post_;
    std::string error_;
};

}  // namespace dream::render::vk
