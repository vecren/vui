export module vui.render:common.stats;
import vui;

export namespace vui::gpu {
struct DrawStats {
    FrameIdentity frame;
    Serial items {}, batches {}, merged_items {}, instance_bytes {};
    Serial resolved_items {}, surface_culled {}, clip_culled {}, used_external_frames {};
    Serial pass_starts {}, pipeline_breaks {}, texture_breaks {}, sampler_breaks {}, disabled_breaks {};
    Serial scissored_batches {}, scissor_updates {};
    Serial clip_elided_items {};
    Serial backdrop_captures {}, backdrop_capture_pixels {}, backdrop_filter_pixels {};
    Serial backdrop_filter_passes {}, backdrop_downsampled {}, backdrop_unavailable {}, backdrop_budget_skips {};
    Serial effect_passes {}, effect_capture_pixels {}, effect_filter_pixels {}, effect_pending {}, effect_unavailable {},
        effect_budget_skips {};
    Serial path_mesh_builds {}, path_mesh_hits {}, path_mesh_vertices {}, path_mesh_cache_bytes {};
    Serial image_prepare_visits {}, image_bindings {}; // Items scanned and distinct image bindings in this frame.
    Serial retained_resolve_hits {}, retained_cull_hits {};
    Serial retained_resolve_items {}, retained_cull_items {};
    Serial retained_batches {}, retained_batch_items {};
    Serial retained_layer_hits {}, retained_layer_updates {}, retained_layer_partial_updates {}, retained_layer_dirty_pixels {};
    Serial sampled_views_resolved {};
    // UI pass commands, excluding scope setup and presentation. Populated during recording.
    Serial pipeline_bind_attempts {}, pipeline_binds_issued {}, pipeline_binds_redundant {};
    Serial descriptor_bind_attempts {}, descriptor_binds_issued {}, descriptor_binds_redundant {};
    Serial scissor_set_attempts {}, scissor_sets_issued {}, scissor_sets_redundant {};
    // Successful descriptor work during preparation, including presentation.
    Serial descriptor_pool_creates {}, descriptor_set_allocations {}, descriptor_update_calls {}, descriptor_writes {};
    Serial descriptor_cache_hits {};
    // CPU graph scratch usage; these chunks have been returned when prepare finishes.
    Serial graph_scratch_used_bytes {}, graph_scratch_reserved_bytes {};
};
} // namespace vui::gpu
