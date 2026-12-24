// SPDX-License-Identifier: MIT
//! ios-sweet (metal50, 24 December 2026): the calls of Metal that 3D programs make and the bridge had none for: draws and dispatches
//! whose counts lie in a buffer, several viewports and scissors, the depth clip mode, tessellation, store actions said late, the
//! resources an argument buffer names, argument encoders, reflection, swizzled views, the sizes a heap wants.
//!
//! The indirect dispatch, the viewport and scissor arrays, the patch draws, the reflection and its JSON, the function's constants and
//! attributes and the sizes are AdrenoMetal's (github.com/UniXNU/AdrenoMetal c9ebd2f, 18 November 2026, MIT), written there for the
//! same runtime; the rest is ours.
use super::*;
use metal2vulkan::bind::ArgumentDescriptor;
use metal2vulkan::metal::{
    BindingAccess, TessellationControlPointIndexType, TessellationFactorFormat, TessellationFactorStepFunction, TessellationPartitionMode,
};
use metal2vulkan::pipeline::TessellationDescriptor;
use metal2vulkan::metal::{DepthClipMode, ResourceUsage, TextureSwizzle, TextureSwizzleChannels};
use metal2vulkan_runtime::{ArgumentEncoder, BlitOption};

pub(super) fn blit_option(value: u64) -> Result<BlitOption, String> {
    Ok(match value {
        0 => BlitOption::None,
        1 => BlitOption::DepthFromDepthStencil,
        2 => BlitOption::StencilFromDepthStencil,
        4 => BlitOption::RowLinearPVRTC,
        other => return Err(format!("blit option {other}")),
    })
}

pub(super) fn swizzle_of(packed: u64) -> Result<Option<TextureSwizzleChannels>, String> {
    if packed == 0 {
        return Ok(None);
    }
    let channel = |shift: u32| raw::<TextureSwizzle>((packed >> shift) & 0xff, "texture swizzle");
    Ok(Some(TextureSwizzleChannels { red: channel(0)?, green: channel(8)?, blue: channel(16)?, alpha: channel(24)? }))
}

/// A post-tessellation vertex function's state; `tessellates` 0 leaves the descriptor's tessellation unset.
#[repr(C)]
pub struct NmbTessellation {
    pub tessellates: u64,
    pub max_factor: u64,
    pub partition_mode: u64,
    pub factor_format: u64,
    pub factor_step_function: u64,
    pub output_winding: u64,
    pub control_point_index_type: u64,
    pub factor_scale_enabled: u64,
}

pub(super) fn tessellation_descriptor(t: &NmbTessellation) -> Result<Option<TessellationDescriptor>, String> {
    if t.tessellates == 0 {
        return Ok(None);
    }
    let mut out = TessellationDescriptor::default();
    out.max_tessellation_factor = u32::try_from(t.max_factor).map_err(|_| "tessellation factor".to_string())?;
    out.partition_mode = raw::<TessellationPartitionMode>(t.partition_mode, "partition mode")?;
    out.factor_format = raw::<TessellationFactorFormat>(t.factor_format, "factor format")?;
    out.factor_step_function = raw::<TessellationFactorStepFunction>(t.factor_step_function, "factor step function")?;
    out.output_winding_order = raw::<Winding>(t.output_winding, "output winding")?;
    out.control_point_index_type = raw::<TessellationControlPointIndexType>(t.control_point_index_type, "control point index type")?;
    out.factor_scale_enabled = t.factor_scale_enabled != 0;
    Ok(Some(out))
}

// ---- draws ----

/// `drawPrimitives:indirectBuffer:indirectBufferOffset:`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_draw_indirect(encoder: *mut NmbEncoder, primitive: u64, indirect: *mut NmbBuffer, offset: u64) -> bool {
    guard(false, || {
        render(encoder)?.draw_primitives_indirect(raw::<PrimitiveType>(primitive, "primitive")?, &get(indirect)?.0, offset)
            .map_err(e("indirect draw"))?;
        Ok(true)
    })
}

/// `drawIndexedPrimitives:indexType:indexBuffer:indexBufferOffset:indirectBuffer:indirectBufferOffset:`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_draw_indexed_indirect(encoder: *mut NmbEncoder, primitive: u64, index_type: u64, indices: *mut NmbBuffer,
                                                   offset: u64, indirect: *mut NmbBuffer, indirect_offset: u64) -> bool {
    guard(false, || {
        render(encoder)?.draw_indexed_primitives_indirect(raw::<PrimitiveType>(primitive, "primitive")?,
                                                          raw::<IndexType>(index_type, "index type")?, &get(indices)?.0, offset,
                                                          &get(indirect)?.0, indirect_offset).map_err(e("indirect indexed draw"))?;
        Ok(true)
    })
}

/// `setDepthClipMode:` (0 clip, 1 clamp).
#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_set_depth_clip_mode(encoder: *mut NmbEncoder, mode: u64) -> bool {
    guard(false, || {
        render(encoder)?.set_depth_clip_mode(raw::<DepthClipMode>(mode, "depth clip mode")?).map_err(e("depth clip mode"))?;
        Ok(true)
    })
}

/// `setColorStoreAction:atIndex:` (`attachment` 0 to 7), `setDepthStoreAction:` (8) and `setStencilStoreAction:` (9).
#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_set_store_action(encoder: *mut NmbEncoder, action: u64, attachment: u32) -> bool {
    guard(false, || {
        let action = StoreAction::from_raw(action).map_err(e("store action"))?;
        let r = render(encoder)?;
        match attachment {
            0..=7 => r.set_color_store_action(action, attachment),
            8 => r.set_depth_store_action(action),
            _ => r.set_stencil_store_action(action),
        }
        .map_err(e("store action"))?;
        Ok(true)
    })
}

// ---- what an argument buffer names ----

/// `useResource:usage:` (compute, `stages` 0) and `useResource:usage:stages:` for a buffer or a texture (one of the two is null).
#[unsafe(no_mangle)]
pub extern "C" fn nmb_encoder_use_resource(encoder: *mut NmbEncoder, buffer: *mut NmbBuffer, texture: *mut NmbTexture, usage: u64,
                                           stages: u64) -> bool {
    guard(false, || {
        let resource = match (optional(buffer)?, optional(texture)?) {
            (Some(b), _) => b.0.as_resource(),
            (None, Some(t)) => t.0.as_resource(),
            _ => return Err("no resource".into()),
        };
        let usage = raw::<ResourceUsage>(usage, "resource usage")?;
        match get_mut(encoder)? {
            NmbEncoder::Compute(c) => c.use_resource(resource, usage),
            NmbEncoder::Render(r) => r.use_resource(resource, usage, raw::<RenderStages>(if stages == 0 { 3 } else { stages }, "stages")?),
            NmbEncoder::Blit(_) => return Err("a blit encoder uses no resource".into()),
        }
        .map_err(e("use resource"))?;
        Ok(true)
    })
}

/// `useHeap:` and `useHeap:stages:`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_encoder_use_heap(encoder: *mut NmbEncoder, heap: *mut NmbHeap, stages: u64) -> bool {
    guard(false, || {
        let heap = &get(heap)?.0;
        match get_mut(encoder)? {
            NmbEncoder::Compute(c) => c.use_heap(heap),
            NmbEncoder::Render(r) => r.use_heap(heap, raw::<RenderStages>(if stages == 0 { 3 } else { stages }, "stages")?),
            NmbEncoder::Blit(_) => return Err("a blit encoder uses no heap".into()),
        }
        .map_err(e("use heap"))?;
        Ok(true)
    })
}

pub struct NmbArgumentEncoder(ArgumentEncoder);

/// `newArgumentEncoderWithBufferIndex:`; null, with the reason, where the function takes no argument buffer there.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_new(function: *mut NmbFunction, index: u32) -> *mut NmbArgumentEncoder {
    guard(std::ptr::null_mut(), || {
        Ok(boxed(NmbArgumentEncoder(get(function)?.0.new_argument_encoder_with_buffer_index(index).map_err(e("argument encoder"))?)))
    })
}

/// One `MTLArgumentDescriptor`.
#[repr(C)]
pub struct NmbArgumentDescriptor {
    pub data_type: u64,
    pub index: u64,
    pub array_length: u64,
    pub access: u64,
    pub texture_type: u64,
    pub constant_block_alignment: u64,
}

/// `newArgumentEncoderWithArguments:`.
///
/// # Safety
/// `arguments` holds `count` records.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nmb_argument_encoder_new_with(device: *mut NmbDevice, arguments: *const NmbArgumentDescriptor, count: usize)
                                                       -> *mut NmbArgumentEncoder {
    guard(std::ptr::null_mut(), || {
        if arguments.is_null() || count == 0 || count > 4096 {
            return Err("no arguments".into());
        }
        // SAFETY: the caller's contract.
        let given = unsafe { std::slice::from_raw_parts(arguments, count) };
        let mut descriptors = Vec::with_capacity(count);
        for d in given {
            let mut out = ArgumentDescriptor::new(raw::<DataType>(d.data_type, "argument type")?, d.index as u32);
            out.array_length = d.array_length as u32;
            out.access = raw::<BindingAccess>(d.access, "argument access")?;
            out.texture_type = raw::<TextureType>(d.texture_type, "texture type")?;
            out.constant_block_alignment = d.constant_block_alignment as u32;
            descriptors.push(out);
        }
        Ok(boxed(NmbArgumentEncoder(get(device)?.0.new_argument_encoder_with_arguments(&descriptors).map_err(e("argument encoder"))?)))
    })
}

/// `newArgumentEncoderForBufferAtIndex:`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_nested(encoder: *mut NmbArgumentEncoder, index: u32) -> *mut NmbArgumentEncoder {
    guard(std::ptr::null_mut(), || {
        Ok(boxed(NmbArgumentEncoder(get(encoder)?.0.new_argument_encoder_for_buffer_at_index(index).map_err(e("nested argument encoder"))?)))
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_release(encoder: *mut NmbArgumentEncoder) {
    release(encoder)
}

/// The encoded length and the alignment, into `out[0]` and `out[1]`.
///
/// # Safety
/// `out` holds two words.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nmb_argument_encoder_layout(encoder: *const NmbArgumentEncoder, out: *mut u64) -> bool {
    guard(false, || {
        let encoder = &get(encoder)?.0;
        if out.is_null() {
            return Err("null out".into());
        }
        // SAFETY: the caller's contract.
        unsafe {
            *out = encoder.encoded_length();
            *out.add(1) = encoder.alignment();
        }
        Ok(true)
    })
}

/// `setArgumentBuffer:startOffset:arrayElement:` (`element` 0: `setArgumentBuffer:offset:`).
#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_set_target(encoder: *mut NmbArgumentEncoder, buffer: *mut NmbBuffer, offset: u64, element: u64) -> bool {
    guard(false, || {
        let buffer = optional(buffer)?.map(|b| &b.0);
        get_mut(encoder)?.0.set_argument_buffer_start_offset_array_element(buffer, offset, element).map_err(e("argument buffer"))?;
        Ok(true)
    })
}

/// `setBuffer:offset:atIndex:`, `setTexture:atIndex:` and `setSamplerState:atIndex:` of an argument encoder.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_set_buffer(encoder: *mut NmbArgumentEncoder, buffer: *mut NmbBuffer, offset: u64, index: u32) -> bool {
    guard(false, || {
        get(encoder)?.0.set_buffer(optional(buffer)?.map(|b| &b.0), offset, index).map_err(e("argument buffer's buffer"))?;
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_set_texture(encoder: *mut NmbArgumentEncoder, texture: *mut NmbTexture, index: u32) -> bool {
    guard(false, || {
        get(encoder)?.0.set_texture(optional(texture)?.map(|t| &t.0), index).map_err(e("argument buffer's texture"))?;
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_set_sampler(encoder: *mut NmbArgumentEncoder, sampler: *mut NmbSampler, index: u32) -> bool {
    guard(false, || {
        get(encoder)?.0.set_sampler_state(optional(sampler)?.map(|s| &s.0), index).map_err(e("argument buffer's sampler"))?;
        Ok(true)
    })
}

/// `gpuResourceID` of a texture (`setTexture:` writes the same word), for argument buffers a program fills by hand.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_texture_gpu_resource_id(texture: *const NmbTexture) -> u64 {
    guard(0, || Ok(get(texture)?.0.gpu_resource_id().0))
}

/// `gpuResourceID` of a sampler made for argument buffers.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_sampler_gpu_resource_id(sampler: *const NmbSampler) -> u64 {
    guard(0, || Ok(get(sampler)?.0.gpu_resource_id().0))
}

/// `constantDataAtIndex:`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_argument_encoder_constant_data(encoder: *mut NmbArgumentEncoder, index: u32) -> *mut c_void {
    guard(std::ptr::null_mut(), || Ok(get(encoder)?.0.constant_data(index).map_err(e("argument buffer's constant"))?.as_ptr() as *mut c_void))
}

fn optional_buffer<'a>(buffer: *mut NmbBuffer) -> Result<Option<&'a Buffer>, String> {
    Ok(optional(buffer)?.map(|b| &b.0))
}

// ---- AdrenoMetal's (see the top) ----

#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_set_viewports(encoder: *mut NmbEncoder, values: *const f64, count: usize) -> bool {
    guard(false, || {
        if count == 0 || count > 16 || values.is_null() { return Err("invalid viewport array".into()); }
        let v = unsafe { std::slice::from_raw_parts(values, count * 6) };
        let viewports: Vec<_> = v.chunks_exact(6).map(|v| Viewport { origin_x:v[0], origin_y:v[1], width:v[2], height:v[3], znear:v[4], zfar:v[5] }).collect();
        render(encoder)?.set_viewports(&viewports).map_err(e("viewports"))?;
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_set_scissors(encoder: *mut NmbEncoder, values: *const u64, count: usize) -> bool {
    guard(false, || {
        if count == 0 || count > 16 || values.is_null() { return Err("invalid scissor array".into()); }
        let v = unsafe { std::slice::from_raw_parts(values, count * 4) };
        let rects: Vec<_> = v.chunks_exact(4).map(|v| ScissorRect::new(v[0],v[1],v[2],v[3])).collect();
        render(encoder)?.set_scissor_rects(&rects).map_err(e("scissor rectangles"))?;
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_compute_dispatch_indirect(encoder: *mut NmbEncoder, buffer: *mut NmbBuffer, offset: u64, per_group: *const u64) -> bool {
    guard(false, || {
        let g = triple(per_group)?;
        compute(encoder)?.dispatch_threadgroups_indirect(&get(buffer)?.0, offset, Size::new(g[0], g[1], g[2]))
            .map_err(e("indirect dispatch"))?;
        Ok(true)
    })
}

/// The four patch draws: `indirect` null takes `patch_start`, `patch_count`, `instances` and `base_instance`, otherwise reads them from
/// it at `indirect_offset`; `control_points_index` null draws the patches' own control points, otherwise indexes them through it.
#[unsafe(no_mangle)]
#[allow(clippy::too_many_arguments)]
pub extern "C" fn nmb_render_draw_patches(encoder: *mut NmbEncoder, control_points: u32, patch_start: u32, patch_count: u32,
                                          patch_index: *mut NmbBuffer, patch_index_offset: u64, control_point_index: *mut NmbBuffer,
                                          control_point_index_offset: u64, instances: u32, base_instance: u32, indirect: *mut NmbBuffer,
                                          indirect_offset: u64) -> bool {
    guard(false, || {
        let r = render(encoder)?;
        let (patch_index, points, indirect) = (optional_buffer(patch_index)?, optional_buffer(control_point_index)?, optional_buffer(indirect)?);
        let patch_index = patch_index;
        let result = match (points, indirect) {
            (None, None) => r.draw_patches(control_points, patch_start, patch_count, patch_index, patch_index_offset, instances, base_instance),
            (None, Some(indirect)) => r.draw_patches_indirect(control_points, patch_index, patch_index_offset, indirect, indirect_offset),
            (Some(points), None) => r.draw_indexed_patches(control_points, patch_start, patch_count, patch_index, patch_index_offset, points,
                                                           control_point_index_offset, instances, base_instance),
            (Some(points), Some(indirect)) => r.draw_indexed_patches_indirect(control_points, patch_index, patch_index_offset, points,
                                                                              control_point_index_offset, indirect, indirect_offset),
        };
        result.map_err(e("patch draw"))?;
        Ok(true)
    })
}

/// `setTessellationFactorBuffer:offset:instanceStride:`; a null buffer unsets it.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_set_tessellation_factor_buffer(encoder: *mut NmbEncoder, buffer: *mut NmbBuffer, offset: u64, instance_stride: u64)
                                                            -> bool {
    guard(false, || {
        let buffer = optional_buffer(buffer)?;
        render(encoder)?.set_tessellation_factor_buffer(buffer, offset, instance_stride).map_err(e("tessellation factor buffer"))?;
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_set_tessellation_factor_scale(encoder: *mut NmbEncoder, scale: f32) -> bool {
    guard(false, || {
        render(encoder)?.set_tessellation_factor_scale(scale);
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_texture_new_view_swizzle(texture: *mut NmbTexture, format: u64, kind: u64, levels: *const u64, slices: *const u64,
                                               swizzle: u64) -> *mut NmbTexture {
    guard(std::ptr::null_mut(), || {
        let t = &get(texture)?.0;
        if levels.is_null() || slices.is_null() {
            return Err("null levels or slices".into());
        }
        // SAFETY: the header's two words each.
        let (l, s) = unsafe { (std::slice::from_raw_parts(levels, 2), std::slice::from_raw_parts(slices, 2)) };
        let ranges = (l[0]..l[0].checked_add(l[1]).ok_or("levels overflow")?, s[0]..s[0].checked_add(s[1]).ok_or("slices overflow")?);
        let channels = swizzle_of(swizzle)?.unwrap_or(TextureSwizzleChannels::DEFAULT);
        let view = t.new_texture_view_with_swizzle(raw::<PixelFormat>(format, "pixel format")?, raw::<TextureType>(kind, "texture type")?,
                                                   ranges.0, ranges.1, channels);
        Ok(boxed(NmbTexture(view.map_err(e("texture view"))?)))
    })
}

/// `heapTextureSizeAndAlignWithDescriptor:`: the bytes the texture takes of a heap and the alignment of its offset, into `out[0]` and
/// `out[1]`; false, with the reason, for a descriptor the runtime refuses.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_device_heap_texture_size_and_align(device: *const NmbDevice, descriptor: *const NmbTextureDescriptor, out: *mut u64) -> bool {
    guard(false, || {
        let answer = get(device)?.0.heap_texture_size_and_align(&texture_descriptor(descriptor)?).map_err(e("heap texture size"))?;
        let out = unsafe { std::slice::from_raw_parts_mut(out, 2) };
        (out[0], out[1]) = (answer.size, answer.align);
        Ok(true)
    })
}

/// `heapBufferSizeAndAlignWithLength:options:`, as `nmb_device_heap_texture_size_and_align` answers a texture.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_device_heap_buffer_size_and_align(device: *const NmbDevice, length: u64, options_word: u64, out: *mut u64) -> bool {
    guard(false, || {
        let answer = get(device)?.0.heap_buffer_size_and_align(length, options(options_word)?);
        let out = unsafe { std::slice::from_raw_parts_mut(out, 2) };
        (out[0], out[1]) = (answer.size, answer.align);
        Ok(true)
    })
}

/// `allocatedSize`: a heap's texture's own answer, any other's what a heap would give it (the runtime models no other).
#[unsafe(no_mangle)]
pub extern "C" fn nmb_texture_allocated_size(device: *const NmbDevice, texture: *const NmbTexture) -> u64 {
    guard(0, || {
        let t = &get(texture)?.0;
        if let Some(size) = t.allocated_size() {
            return Ok(size);
        }
        // SAFETY: words only, for all of which zero is a value.
        let mut words: NmbTextureDescriptor = unsafe { std::mem::zeroed() };
        nmb_texture_describe(texture, &mut words);
        Ok(get(device)?.0.heap_texture_size_and_align(&texture_descriptor(&words)?).map_err(e("texture size"))?.size)
    })
}

/// `makeAliasable` and `isAliasable` of a heap's texture or buffer (one of the two is null).
#[unsafe(no_mangle)]
pub extern "C" fn nmb_resource_make_aliasable(buffer: *mut NmbBuffer, texture: *mut NmbTexture) -> bool {
    guard(false, || {
        match (optional(buffer)?, optional(texture)?) {
            (Some(b), _) => b.0.make_aliasable(),
            (None, Some(t)) => t.0.make_aliasable(),
            _ => return Err("no resource".into()),
        }
        .map_err(e("make aliasable"))?;
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_resource_is_aliasable(buffer: *mut NmbBuffer, texture: *mut NmbTexture) -> bool {
    guard(false, || Ok(match (optional(buffer)?, optional(texture)?) {
        (Some(b), _) => b.0.is_aliasable(),
        (None, Some(t)) => t.0.is_aliasable(),
        _ => false,
    }))
}

/// `patchType`: 0 (none) for a function other than a post-tessellation vertex function.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_function_patch_type(function: *const NmbFunction) -> u64 {
    guard(0, || Ok(get(function)?.0.patch_type().map_err(e("patch type"))?.as_raw() as u64))
}

/// `patchControlPointCount`: -1 for no patch, or a patch that states no count.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_function_patch_control_point_count(function: *const NmbFunction) -> i64 {
    guard(-1, || Ok(get(function)?.0.patch_control_point_count().map_err(e("patch control point count"))?.map_or(-1, i64::from)))
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_queue_new_with_max_command_buffer_count(device: *mut NmbDevice, count: usize) -> *mut NmbQueue {
    guard(std::ptr::null_mut(), || {
        let queue = get(device)?.0.new_command_queue_with_max_command_buffer_count(count).map_err(e("command queue"))?;
        Ok(Box::into_raw(Box::new(NmbQueue(queue))))
    })
}

/// The reflection of the render pipeline `descriptor` describes: `{"vertex":[...],"fragment":[...]}`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_render_pipeline_reflection(descriptor: *const NmbRenderPipelineDescriptor) -> *mut NmbReflection {
    guard(std::ptr::null_mut(), || {
        let budget = metal2vulkan::Budget::with_deadline(None);
        let reflection = render_descriptor(descriptor)?.reflection(&budget).map_err(e("render pipeline reflection"))?;
        let mut json = String::from("{");
        reflection_json::stage(&mut json, "vertex", reflection.vertex_bindings());
        json.push(',');
        reflection_json::stage(&mut json, "fragment", reflection.fragment_bindings());
        json.push('}');
        reflection_handle(json)
    })
}

/// The reflection of the compute pipeline `descriptor` describes: `{"bindings":[...]}`.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_compute_pipeline_reflection(descriptor: *const NmbComputePipelineDescriptor) -> *mut NmbReflection {
    guard(std::ptr::null_mut(), || {
        let budget = metal2vulkan::Budget::with_deadline(None);
        let reflection = compute_descriptor(descriptor)?.reflection(&budget).map_err(e("compute pipeline reflection"))?;
        let mut json = String::from("{");
        reflection_json::stage(&mut json, "bindings", reflection.bindings());
        json.push('}');
        reflection_handle(json)
    })
}

/// The reflection's JSON, valid until its release.
#[unsafe(no_mangle)]
pub extern "C" fn nmb_reflection_json(reflection: *const NmbReflection) -> *const c_char {
    guard(std::ptr::null(), || Ok(get(reflection)?.0.as_ptr()))
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_reflection_release(reflection: *mut NmbReflection) {
    release(reflection)
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_function_attribute_count(function: *const NmbFunction) -> i32 {
    guard(-1, || Ok(get(function)?.0.stage_input_attributes().map_err(e("function attributes"))?.map_or(0, |a| a.len() as i32)))
}

/// # Safety
/// `name` has `capacity` writable bytes and `facts` holds five writable words.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nmb_function_attribute_at(function: *const NmbFunction, at: u32, name: *mut c_char,
                                                capacity: usize, facts: *mut u64) -> usize {
    guard(0, || {
        let attributes = get(function)?.0.stage_input_attributes().map_err(e("function attributes"))?.unwrap_or_default();
        let a = attributes.get(at as usize).ok_or("function attribute index")?;
        if facts.is_null() { return Err("null attribute facts".into()); }
        let values = [a.attribute_index() as u64, a.attribute_type().as_raw() as u64, a.is_active() as u64,
                      a.is_patch_data() as u64, a.is_patch_control_point_data() as u64];
        // SAFETY: the caller supplies five writable words.
        unsafe { std::ptr::copy_nonoverlapping(values.as_ptr(), facts, values.len()); }
        Ok(copy_out(a.name(), name, capacity))
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_function_constant_count(function: *const NmbFunction) -> u32 {
    guard(0, || Ok(get(function)?.0.function_constants_dictionary().map_err(e("function constants"))?.len() as u32))
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_function_constant_at(function: *const NmbFunction, at: u32, name: *mut c_char, capacity: usize, index: *mut u64,
                                           data_type: *mut u64, required: *mut bool) -> bool {
    guard(false, || {
        let constants = get(function)?.0.function_constants_dictionary().map_err(e("function constants"))?;
        let (key, constant) = constants.iter().nth(at as usize).ok_or("no such constant")?;
        if name.is_null() || capacity == 0 || index.is_null() || data_type.is_null() || required.is_null() {
            return Err("null out".into());
        }
        let bytes = key.as_bytes();
        let n = bytes.len().min(capacity - 1);
        // SAFETY: the caller gives `capacity` bytes at `name` and one word at each other pointer.
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), name as *mut u8, n);
            *name.add(n) = 0;
            *index = u64::from(constant.index());
            *data_type = u64::from(constant.data_type().as_raw());
            *required = constant.is_required();
        }
        Ok(true)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn nmb_function_constant_name_size(function: *const NmbFunction, at: u32) -> usize {
    guard(0, || {
        let constants = get(function)?.0.function_constants_dictionary().map_err(e("function constants"))?;
        Ok(constants.iter().nth(at as usize).ok_or("no such constant")?.0.len() + 1)
    })
}


pub struct NmbReflection(std::ffi::CString);

mod reflection_json {
    use metal2vulkan::reflection::{ArrayType, Binding, PointerType, StructType, TextureReferenceType};
    use std::fmt::Write;

    fn string(out: &mut String, s: &str) {
        out.push('"');
        for c in s.chars() {
            match c {
                '"' => out.push_str("\\\""),
                '\\' => out.push_str("\\\\"),
                c if (c as u32) < 0x20 => {
                    let _ = write!(out, "\\u{:04x}", c as u32);
                }
                c => out.push(c),
            }
        }
        out.push('"');
    }

    fn structure(out: &mut String, s: &StructType) {
        out.push_str("{\"members\":[");
        for (i, m) in s.members().iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push_str("{\"name\":");
            string(out, m.name());
            let _ = write!(out, ",\"offset\":{},\"dataType\":{},\"argumentIndex\":{}", m.offset(), m.data_type().as_raw(), m.argument_index());
            if let Some(t) = m.struct_type() {
                out.push_str(",\"struct\":");
                structure(out, t);
            }
            if let Some(t) = m.array_type() {
                out.push_str(",\"array\":");
                array(out, t);
            }
            if let Some(t) = m.pointer_type() {
                out.push_str(",\"pointer\":");
                pointer(out, t);
            }
            if let Some(t) = m.texture_reference_type() {
                out.push_str(",\"texture\":");
                texture_reference(out, t);
            }
            out.push('}');
        }
        out.push_str("]}");
    }

    fn array(out: &mut String, a: &ArrayType) {
        let _ = write!(out, "{{\"elementType\":{},\"length\":{},\"stride\":{},\"argumentIndexStride\":{}", a.element_type().as_raw(),
                       a.array_length(), a.stride(), a.argument_index_stride());
        if let Some(t) = a.element_struct_type() {
            out.push_str(",\"struct\":");
            structure(out, t);
        }
        if let Some(t) = a.element_array_type() {
            out.push_str(",\"array\":");
            array(out, t);
        }
        if let Some(t) = a.element_pointer_type() {
            out.push_str(",\"pointer\":");
            pointer(out, t);
        }
        if let Some(t) = a.element_texture_reference_type() {
            out.push_str(",\"texture\":");
            texture_reference(out, t);
        }
        out.push('}');
    }

    fn pointer(out: &mut String, p: &PointerType) {
        let _ = write!(out, "{{\"elementType\":{},\"access\":{},\"alignment\":{},\"size\":{},\"argumentBuffer\":{}", p.element_type().as_raw(),
                       p.access().as_raw(), p.alignment(), p.data_size(), p.element_is_argument_buffer());
        if let Some(t) = p.element_struct_type() {
            out.push_str(",\"struct\":");
            structure(out, t);
        }
        if let Some(t) = p.element_array_type() {
            out.push_str(",\"array\":");
            array(out, t);
        }
        out.push('}');
    }

    fn texture_reference(out: &mut String, t: &TextureReferenceType) {
        let _ = write!(out, "{{\"dataType\":{},\"textureType\":{},\"access\":{},\"depth\":{}}}", t.texture_data_type().as_raw(),
                       t.texture_type().as_raw(), t.access().as_raw(), t.is_depth_texture());
    }

    fn binding(out: &mut String, b: &Binding) {
        out.push_str("{\"name\":");
        string(out, b.name());
        let _ = write!(out, ",\"type\":{},\"access\":{},\"index\":{},\"used\":{},\"argument\":{}", b.binding_type().as_raw(), b.access().as_raw(),
                       b.index(), b.is_used(), b.is_argument());
        if let Some(buffer) = b.buffer() {
            let _ = write!(out, ",\"buffer\":{{\"alignment\":{},\"size\":{},\"dataType\":{}", buffer.buffer_alignment(), buffer.buffer_data_size(),
                           buffer.buffer_data_type().as_raw());
            if let Some(t) = buffer.buffer_struct_type() {
                out.push_str(",\"struct\":");
                structure(out, t);
            }
            if let Some(t) = buffer.buffer_pointer_type() {
                out.push_str(",\"pointer\":");
                pointer(out, t);
            }
            out.push('}');
        }
        if let Some(t) = b.threadgroup() {
            let _ = write!(out, ",\"threadgroup\":{{\"alignment\":{},\"size\":{}}}", t.threadgroup_memory_alignment(), t.threadgroup_memory_data_size());
        }
        if let Some(t) = b.texture() {
            let _ = write!(out, ",\"texture\":{{\"textureType\":{},\"dataType\":{},\"depth\":{},\"arrayLength\":{}}}", t.texture_type().as_raw(),
                           t.texture_data_type().as_raw(), t.is_depth_texture(), t.array_length());
        }
        out.push('}');
    }

    /// `"name":[binding,...]`.
    pub(super) fn stage(out: &mut String, name: &str, bindings: &[Binding]) {
        let _ = write!(out, "\"{name}\":[");
        for (i, b) in bindings.iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            binding(out, b);
        }
        out.push(']');
    }
}

fn reflection_handle(json: String) -> Result<*mut NmbReflection, String> {
    Ok(boxed(NmbReflection(std::ffi::CString::new(json).map_err(|_| "a NUL in the reflection".to_string())?)))
}
