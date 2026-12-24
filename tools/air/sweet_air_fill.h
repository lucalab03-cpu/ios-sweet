/*
 * sweet_air_fill.h -- air77 (24 December 2026): the colour of a plain fill, worked out by the processor.
 *
 * air75 makes the fills that begin a pass of the whole screen the pass's clear. On the phone it looked at none: it asked of a fill's shaders
 * that they hand the vertices' colour through as it is, and CoreAnimation's own do something with it on the way ("its fragment stage
 * shows input 0, its vertex stage hands on the colour in 0", round 92). So the shaders are run here instead, for the vertices of the
 * draw: a stage without textures, branches or anything else of the GPU's is a short list of sums over its constants, its vertices and
 * its constant buffers, and Mesa has a function that does each of them (nir_eval_const_opcode, the compiler's own constant folding).
 *
 * Part 1 (sweet_air_keep.h's, under the library's lock) writes a stage down as such a list when its pipeline is made; part 2 runs it.
 * A stage that cannot be written down says why, and its fills are drawn as before.
 */

#if SWEET_KEEP_PART == 1

#define FILL_STEPS 256
#define FILL_VALUES 1024
#define FILL_NONE 0xffff

enum { FILL_SUM, FILL_CONSTANT, FILL_INPUT };

struct sweet_fill_step {
   uint8_t kind, comps, bits, component;
   uint16_t op;                     /* nir_op; the constant buffer; the input's location */
   uint16_t to;                     /* its values begin here */
   uint32_t offset;                 /* bytes in the constant buffer */
   uint16_t from[4][4];             /* a sum's sources, each component's value */
};

struct sweet_fill_stage {
   unsigned steps, values, floats;
   struct sweet_fill_step *step;
   nir_const_value *value;          /* the constants in their places */
   uint16_t out[33][4];             /* varyings 0 to 31, and what a fragment stage writes: the values, or FILL_NONE */
   uint8_t out_bits[33];
   uint32_t in;                     /* a fragment stage: the varyings it reads */
};

/* why the last stage could not be written down */
static const char *sweet_fill_why;

static void
sweet_fill_free(struct sweet_fill_stage *f)
{
   if (f == NULL)
      return;
   free(f->step);
   free(f->value);
   free(f);
}

/* the stage as a list of sums, or NULL (sweet_fill_why). `nir`: with its constants folded */
static struct sweet_fill_stage *
sweet_fill_write_down(nir_shader *nir)
{
   const bool vertex = nir->info.stage == MESA_SHADER_VERTEX;
   nir_function_impl *impl = nir_shader_get_entrypoint(nir);
   struct sweet_fill_stage *f = NULL;
   uint16_t *at = NULL;             /* where a definition's values begin */
   const char **bad = NULL;         /* ... or why it has none */
   uint8_t *want = NULL;            /* the steps that something asks for */

   sweet_fill_why = "out of memory";
   if (impl == NULL)
      return NULL;
   if (nir_start_block(impl) != nir_impl_last_block(impl)) {
      sweet_fill_why = "it branches";
      return NULL;
   }
   nir_index_ssa_defs(impl);
   f = calloc(1, sizeof(*f));
   at = malloc((impl->ssa_alloc + 1) * sizeof(*at));
   bad = calloc(impl->ssa_alloc + 1, sizeof(*bad));
   want = calloc(FILL_STEPS, 1);
   if (f == NULL || at == NULL || bad == NULL || want == NULL)
      goto no;
   f->step = calloc(FILL_STEPS, sizeof(*f->step));
   f->value = calloc(FILL_VALUES, sizeof(*f->value));
   if (f->step == NULL || f->value == NULL)
      goto no;
   memset(at, 0xff, (impl->ssa_alloc + 1) * sizeof(*at));
   memset(f->out, 0xff, sizeof(f->out));
   f->floats = nir->info.float_controls_execution_mode;

   nir_foreach_instr(instr, nir_start_block(impl)) {
      nir_def *def = nir_instr_def(instr);
      const char *no = NULL;

      if (def != NULL && (f->values + 4 > FILL_VALUES || f->steps == FILL_STEPS)) {
         sweet_fill_why = "it is long";
         goto no;
      }

      struct sweet_fill_step *s = &f->step[MIN2(f->steps, FILL_STEPS - 1)];
      bool step = false;

      if (def != NULL && def->num_components > 4) {
         no = "a wide vector";
      } else if (instr->type == nir_instr_type_load_const) {
         memcpy(&f->value[f->values], nir_instr_as_load_const(instr)->value, def->num_components * sizeof(f->value[0]));
      } else if (instr->type == nir_instr_type_alu) {
         const nir_alu_instr *alu = nir_instr_as_alu(instr);
         const nir_op_info *op = &nir_op_infos[alu->op];

         if (op->num_inputs > 4) {
            no = op->name;
         } else {
            /* (as nir_opt_constant_folding.c finds it) */
            unsigned bits = nir_alu_type_get_type_size(op->output_type) ? 0 : def->bit_size;

            for (unsigned i = 0; no == NULL && i < op->num_inputs; i++) {
               const nir_def *src = alu->src[i].src.ssa;

               if (bits == 0 && !nir_alu_type_get_type_size(op->input_types[i]))
                  bits = src->bit_size;
               if (bad[src->index] != NULL)
                  no = bad[src->index];
               for (unsigned c = 0; no == NULL && c < nir_ssa_alu_instr_src_components(alu, i); c++) {
                  if (c >= 4)
                     no = op->name;
                  else
                     s->from[i][c] = at[src->index] + alu->src[i].swizzle[c];
               }
            }
            s->kind = FILL_SUM;
            s->op = alu->op;
            s->bits = bits ? bits : 32;
            step = true;
         }
      } else if (instr->type == nir_instr_type_intrinsic) {
         nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);

         switch (in->intrinsic) {
         case nir_intrinsic_load_ubo:
            if (!nir_src_is_const(in->src[0]) || !nir_src_is_const(in->src[1]) || nir_src_as_uint(in->src[0]) >= 31 || def->bit_size < 8) {
               no = "a constant buffer read somewhere";
               break;
            }
            s->kind = FILL_CONSTANT;
            s->op = nir_src_as_uint(in->src[0]);
            s->offset = nir_src_as_uint(in->src[1]);
            s->bits = def->bit_size;
            step = true;
            break;
         case nir_intrinsic_load_input:
         case nir_intrinsic_load_interpolated_input: {
            const nir_src *offset = nir_get_io_offset_src(in);
            const unsigned location = nir_intrinsic_io_semantics(in).location;
            const unsigned first = vertex ? VERT_ATTRIB_GENERIC0 : VARYING_SLOT_VAR0;

            if (offset == NULL || !nir_src_is_const(*offset) || nir_src_as_uint(*offset) != 0 || location < first ||
                location >= first + (vertex ? 16 : 32) || nir_intrinsic_component(in) + def->num_components > 4 || def->bit_size < 16) {
               no = "an input of its own";
               break;
            }
            s->kind = FILL_INPUT;
            s->op = location - first;
            s->component = nir_intrinsic_component(in);
            s->bits = def->bit_size;
            step = true;
            break;
         }
         case nir_intrinsic_store_output: {
            const nir_src *offset = nir_get_io_offset_src(in);
            const unsigned location = nir_intrinsic_io_semantics(in).location;
            const nir_def *src = in->src[0].ssa;
            int slot = -1;

            if (vertex && location >= VARYING_SLOT_VAR0 && location < VARYING_SLOT_VAR0 + 32)
               slot = location - VARYING_SLOT_VAR0;
            else if (!vertex && (location == FRAG_RESULT_DATA0 || location == FRAG_RESULT_COLOR))
               slot = 32;
            if (slot < 0)
               break;
            if (offset == NULL || !nir_src_is_const(*offset) || nir_src_as_uint(*offset) != 0 ||
                nir_intrinsic_io_semantics(in).dual_source_blend_index != 0) {
               sweet_fill_why = "an output of its own";
               goto no;
            }
            /* (a varying nobody can work out is missing only to a fragment stage that reads it) */
            for (unsigned c = 0; c < src->num_components && c + nir_intrinsic_component(in) < 4; c++) {
               if (!(nir_intrinsic_write_mask(in) & (1u << c)))
                  continue;
               if (bad[src->index] != NULL && slot == 32) {
                  sweet_fill_why = bad[src->index];
                  goto no;
               }
               f->out[slot][c + nir_intrinsic_component(in)] = bad[src->index] != NULL ? FILL_NONE : at[src->index] + c;
               f->out_bits[slot] = src->bit_size;
            }
            break;
         }
         case nir_intrinsic_load_barycentric_pixel:
         case nir_intrinsic_load_barycentric_centroid:
         case nir_intrinsic_load_barycentric_sample:
            no = "barycentrics";
            break;
         default:
            if (def == NULL) {
               sweet_fill_why = nir_intrinsic_infos[in->intrinsic].name;
               goto no;
            }
            no = nir_intrinsic_infos[in->intrinsic].name;
            break;
         }
      } else if (def != NULL) {
         no = instr->type == nir_instr_type_undef ? "a value nobody set" : instr->type == nir_instr_type_tex ? "a texture" : "something else";
      } else {
         sweet_fill_why = "something else";
         goto no;
      }

      if (def == NULL)
         continue;
      if (no != NULL) {
         bad[def->index] = no;
         memset(s, 0, sizeof(*s));
         continue;
      }
      at[def->index] = f->values;
      if (step) {
         s->comps = def->num_components;
         s->to = f->values;
         f->steps++;
      }
      f->values += def->num_components;
   }

   if (vertex) {
      sweet_fill_why = "it hands nothing on";
   } else {
      sweet_fill_why = "it writes no whole colour";
      for (unsigned c = 0; c < 4; c++) {
         if (f->out[32][c] == FILL_NONE)
            goto no;
      }
   }

   /* only what the outputs ask for, from the last step back */
   uint8_t asked[FILL_VALUES];
   bool any = false;

   memset(asked, 0, sizeof(asked));
   for (unsigned o = 0; o < 33; o++) {
      for (unsigned c = 0; c < 4; c++) {
         if (f->out[o][c] != FILL_NONE)
            asked[f->out[o][c]] = any = true;
      }
   }
   if (!any)
      goto no;
   for (unsigned i = f->steps; i-- > 0;) {
      const struct sweet_fill_step *s = &f->step[i];

      for (unsigned c = 0; c < s->comps; c++)
         want[i] |= asked[s->to + c];
      if (!want[i])
         continue;
      if (s->kind == FILL_SUM) {
         const nir_op_info *op = &nir_op_infos[s->op];

         for (unsigned k = 0; k < op->num_inputs; k++) {
            const unsigned n = op->input_sizes[k] ? op->input_sizes[k] : s->comps;

            for (unsigned c = 0; c < n; c++)
               asked[s->from[k][c]] = true;
         }
      } else if (s->kind == FILL_INPUT && !vertex) {
         f->in |= 1u << s->op;
      }
   }

   unsigned kept = 0;

   for (unsigned i = 0; i < f->steps; i++) {
      if (want[i])
         f->step[kept++] = f->step[i];
   }
   f->steps = kept;
   f->step = realloc(f->step, MAX2(kept, 1) * sizeof(*f->step));        /* (smaller: it does not fail) */
   f->value = realloc(f->value, MAX2(f->values, 1) * sizeof(*f->value));
   sweet_fill_why = NULL;
   free(at);
   free(bad);
   free(want);
   return f;

no:
   sweet_fill_free(f);
   free(at);
   free(bad);
   free(want);
   return NULL;
}

#else /* part 2 */

#include "nir_constant_expressions.h"

/* a stage's sums done over `v`, its constants there already: false where something is not to be had */
static bool
fill_run(const struct sweet_fill_stage *f, nir_const_value *v, const struct rwa_render *render, const struct rwa_draw *draw, bool fragment,
         int64_t vertex, const struct sweet_fill_stage *before, const nir_const_value *handed)
{
   const struct rwa_bindings *bound = fragment ? &draw->fragment : &draw->vertex;
   const struct rwa_buffer_bind *table = fragment ? draw->fragment_buffer_table : draw->vertex_buffer_table;
   const unsigned tabled = fragment ? draw->fragment_buffer_table_count : draw->vertex_buffer_table_count;

   memcpy(v, f->value, f->values * sizeof(*v));
   for (unsigned i = 0; i < f->steps; i++) {
      const struct sweet_fill_step *s = &f->step[i];

      if (s->kind == FILL_SUM) {
         const nir_op_info *op = &nir_op_infos[s->op];
         nir_const_value from[4][NIR_MAX_VEC_COMPONENTS], to[NIR_MAX_VEC_COMPONENTS];
         nir_const_value *each[NIR_ALU_MAX_INPUTS];

         memset(to, 0, sizeof(to));
         for (unsigned k = 0; k < op->num_inputs; k++) {
            const unsigned n = op->input_sizes[k] ? op->input_sizes[k] : s->comps;

            for (unsigned c = 0; c < n; c++)
               from[k][c] = v[s->from[k][c]];
            each[k] = from[k];
         }
         nir_eval_const_opcode(s->op, to, s->comps, s->bits, each, f->floats);
         memcpy(&v[s->to], to, s->comps * sizeof(*v));
      } else if (s->kind == FILL_CONSTANT) {
         const struct rwa_buffer *b = s->op < bound->buffer_count ? bound->buffers[s->op] : NULL;
         const size_t begin = (table != NULL && s->op < tabled && table[s->op].buffer != NULL ? table[s->op].offset : 0) + (size_t)s->offset;
         const unsigned size = s->bits / 8;

         if (b == NULL || b->map == NULL || b->sweet_gpu_writes || begin > b->size || b->size - begin < (size_t)size * s->comps)
            return false;
         for (unsigned c = 0; c < s->comps; c++) {
            memset(&v[s->to + c], 0, sizeof(*v));
            memcpy(&v[s->to + c], (const uint8_t *)b->map + begin + c * size, size);
         }
      } else if (fragment) {
         for (unsigned c = 0; c < s->comps; c++) {
            const uint16_t at = before->out[s->op][s->component + c];
            const unsigned bits = before->out_bits[s->op];

            if (at == FILL_NONE)
               return false;
            v[s->to + c] = handed[at];
            if (bits != s->bits)
               v[s->to + c] = nir_const_value_for_float(nir_const_value_as_float(handed[at], bits), s->bits);
         }
      } else {
         const struct rwa_vertex_state *vst = &render->vstate;
         union { float f[4]; uint32_t u[4]; } read;
         unsigned e = 0;

         while (e < vst->count && vst->attribute[e] != s->op)
            e++;
         if (e == vst->count)
            return false;

         const unsigned k = vst->element[e].vertex_buffer_index;
         const enum pipe_format format = vst->element[e].src_format;
         const struct rwa_vertex_stream *stream = k < draw->vertex_stream_count && draw->vertex_streams ? &draw->vertex_streams[k] : NULL;

         if (stream == NULL || stream->buffer == NULL || stream->buffer->map == NULL || stream->buffer->sweet_gpu_writes ||
             !(vst->per_vertex & (1u << k)) || util_format_get_blocksize(format) > 16)
            return false;

         const uint64_t begin = stream->offset + (uint64_t)vst->stride[k] * (uint64_t)vertex + vst->element[e].src_offset;

         if (begin + util_format_get_blocksize(format) > stream->buffer->size)
            return false;
         util_format_unpack_rgba(format, &read, (const uint8_t *)stream->buffer->map + begin, 1);
         for (unsigned c = 0; c < s->comps; c++) {
            memset(&v[s->to + c], 0, sizeof(*v));
            if (util_format_is_pure_integer(format))
               v[s->to + c].u32 = read.u[s->component + c];     /* (little end first: right for 16 bits too) */
            else
               v[s->to + c] = nir_const_value_for_float(read.f[s->component + c], s->bits);
         }
      }
   }
   return true;
}

/* the one colour that the draw gives all of its pixels: false where it has more than one, or something cannot be known */
static bool
fill_colour(const struct rwa_render *render, const struct rwa_draw *draw, float colour[4])
{
   const struct sweet_fill_stage *vs = render->sweet_loads[1].sums, *fs = render->sweet_loads[0].sums;
   static nir_const_value first[FILL_VALUES], other[FILL_VALUES];     /* (under the library's lock) */

   if (vs == NULL || fs == NULL || draw->vertex_count == 0 || draw->vertex_count > 6)
      return false;
   for (unsigned i = 0; i < draw->vertex_count; i++) {
      int64_t vertex = (int64_t)draw->vertex_start + i;

      if (draw->index_buffer != NULL) {
         const struct rwa_buffer *b = draw->index_buffer;
         const unsigned size = draw->index_type == 0 ? 2 : 4;
         const uint64_t at = draw->index_buffer_offset + (uint64_t)i * size;
         uint32_t index = 0;

         if (draw->index_type > 1 || b->map == NULL || b->sweet_gpu_writes || at + size > b->size)
            return false;
         memcpy(&index, (const uint8_t *)b->map + at, size);
         vertex = (int64_t)index + draw->base_vertex;
      }
      if (vertex < 0 || !fill_run(vs, i == 0 ? first : other, render, draw, false, vertex, NULL, NULL))
         return false;
      for (unsigned slots = i == 0 ? 0 : fs->in; slots != 0; slots &= slots - 1) {
         const unsigned slot = ffs(slots) - 1;

         for (unsigned c = 0; c < 4; c++) {
            const uint16_t at = vs->out[slot][c];

            if (at != FILL_NONE && nir_const_value_as_uint(first[at], vs->out_bits[slot]) != nir_const_value_as_uint(other[at], vs->out_bits[slot]))
               return false;
         }
      }
   }
   if (!fill_run(fs, other, render, draw, true, 0, vs, first))
      return false;
   for (unsigned c = 0; c < 4; c++)
      colour[c] = (float)nir_const_value_as_float(other[fs->out[32][c]], fs->out_bits[32]);
   return true;
}

#endif
