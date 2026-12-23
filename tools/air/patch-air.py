#!/usr/bin/env python3
"""air (ios-sweet): HakiOS-MTK's Metal driver on our kernel (tools/air/README.md).

  patch-air.py mesa   MESA-TREE HK-CHECKOUT AIR-DIR     after tools/mesa-ios/patch-mesa.py, on Mesa 25.0.7
  patch-air.py plugin HK-CHECKOUT OUT-DIR AIR-DIR       their plug-in's sources, made ours, into OUT-DIR

HK-CHECKOUT is github.com/oosexgang/xnu-kernel-mtk-helio at the pin in air-ios.yml (MIT). AIR-DIR is tools/air.
Every edit names the text it expects and stops the build when that text is not there exactly once.
"""
import os
import re
import shutil
import subprocess
import sys


def rd(p):
    with open(p, encoding='utf-8') as f:
        return f.read()


def wr(p, s):
    with open(p, 'w', encoding='utf-8') as f:
        f.write(s)


def sub_once(path, old, new):
    s = rd(path)
    if s.count(old) != 1:
        sys.exit("patch-air: %s: anchor found %d times, expected 1:\n%s" % (path, s.count(old), old))
    wr(path, s.replace(old, new))


def sub_all(path, old, new, least):
    s = rd(path)
    n = s.count(old)
    if n < least:
        sys.exit("patch-air: %s: %r found %d times, expected at least %d" % (path, old, n, least))
    wr(path, s.replace(old, new))
    return n


def run_patch(tree, text, what):
    r = subprocess.run(['patch', '-p1', '-N', '-s'], cwd=tree, input=text.encode(),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        sys.exit("patch-air: %s does not apply:\n%s" % (what, r.stdout.decode(errors='replace')))


def without_files(patch_text, drop):
    """The unified diff without the sections of the files in `drop` (paths after a/ and b/)."""
    out, keep = [], True
    lines = patch_text.splitlines(keepends=True)
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith('--- ') and i + 1 < len(lines) and lines[i + 1].startswith('+++ '):
            path = lines[i + 1][4:].split('\t')[0].strip()
            path = path[2:] if path.startswith('b/') else path
            keep = path not in drop
        if keep:
            out.append(line)
        i += 1
    return ''.join(out)


def air17_mesa_batches(tree):
    """air17 (2026-12-12): air16 showed the fetch reads real values once every pipeline draws without hardware blending
    (the panel's snapshot: (0,0,255,255) everywhere = 0.5 x what was read + 0.5 red, grown over the frames -- a read of
    0 would stay at 128). But a pass loads what the frame before left (CoreAnimation redraws what changed), so that
    proves only that the read sees the PRELOADED picture, not what earlier draws of the same pass wrote -- and
    rwm_xm_blend=0's black status bar says the second fails. pan_job.c panfrost_batch_to_fb_info:
    - air.args "air_forceclear=1": no colour target is preloaded, each starts at (0,0,0,0) (a clear of 0 in its
      place). With air_fetchtest=1 air_noblend=1 a pixel then shows how many draws of ITS batch it saw: 128, 192,
      224... if the read sees earlier draws of the batch, 128 only if it does not;
    - "air17: batch with a fetch ..." once per combination (48): size, colour buffers and formats, the clear / read /
      draws masks, which targets are preloaded and valid -- for the batches that a draw reading its targets went into
      (pan_cmdstream.c marks them)."""
    pj = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_job.c')
    sub_once(pj, '#include "pan_util.h"\n', """#include "pan_util.h"
#include <stdio.h>   /* ios-sweet air17 */

/* ios-sweet air17: the batch the last draw reading its targets went into (pan_cmdstream.c), and air_forceclear=1 */
const void *sweet_air17_fetch_batch;
extern void sweet_air_line(const char *text, size_t len);

static bool
sweet_air17_forceclear(void)
{
   static int on = -1;

   if (on < 0) {
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);

         text[n] = '\\0';
         fclose(f);
      }
      on = strstr(text, "air_forceclear=1") != NULL;
      if (on)
         sweet_air_line("air17: colour targets not preloaded (air_forceclear=1)",
                        sizeof("air17: colour targets not preloaded (air_forceclear=1)") - 1);
   }
   return on;
}
""")
    sub_once(pj, """            BITSET_TEST(prsrc->valid.data, fb->rts[i].view->first_level))))
         fb->rts[i].preload = true;
   }
""", """            BITSET_TEST(prsrc->valid.data, fb->rts[i].view->first_level))))
         fb->rts[i].preload = true;
      if (fb->rts[i].preload)   /* ios-sweet air17 */
         sweet_preloaded |= 1u << i;
      if (BITSET_TEST(prsrc->valid.data, fb->rts[i].view->first_level))
         sweet_valid |= 1u << i;
      if (fb->rts[i].preload && sweet_air17_forceclear()) {
         fb->rts[i].preload = false;
         fb->rts[i].clear = true;
         memset(fb->rts[i].clear_value, 0, sizeof(fb->rts[i].clear_value));
      }
   }
   if (batch == sweet_air17_fetch_batch) {   /* ios-sweet air17: a batch with a draw reading its targets */
      static uint64_t seen[48];
      static unsigned nseen;
      const unsigned f0 = batch->key.nr_cbufs > 0 && batch->key.cbufs[0] ? (unsigned)batch->key.cbufs[0]->format : 0;
      const unsigned f1 = batch->key.nr_cbufs > 1 && batch->key.cbufs[1] ? (unsigned)batch->key.cbufs[1]->format : 0;
      const uint64_t key = (uint64_t)(sweet_preloaded & 0xff) | (uint64_t)(sweet_valid & 0xff) << 8 |
                           (uint64_t)(batch->clear & 0xff) << 16 | (uint64_t)(batch->read & 0xff) << 24 |
                           (uint64_t)(batch->draws & 0xff) << 32 | (uint64_t)(batch->key.nr_cbufs & 0xf) << 40 |
                           (uint64_t)(f0 & 0x3ff) << 44 | (uint64_t)(f1 & 0x3ff) << 54;
      bool fresh = nseen < 48;

      for (unsigned k = 0; fresh && k < nseen; k++)
         fresh = seen[k] != key;
      if (fresh) {
         char line[240];
         int n;

         seen[nseen++] = key;
         n = snprintf(line, sizeof(line),
                      "air17: batch with a fetch: %ux%u (area %u,%u-%u,%u), %u cbuf(s) formats %u/%u, clear 0x%x "
                      "read 0x%x draws 0x%x, preloaded 0x%x valid 0x%x, %u draw(s)",
                      (unsigned)batch->key.width, (unsigned)batch->key.height, batch->minx, batch->miny,
                      batch->maxx, batch->maxy, batch->key.nr_cbufs, f0, f1, batch->clear, batch->read,
                      batch->draws, sweet_preloaded, sweet_valid, (unsigned)batch->draw_count);
         if (n > 0)
            sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      }
      sweet_air17_fetch_batch = NULL;   /* a batch struct is reused: the next one marks itself */
   }
""")
    sub_once(pj, """   static const unsigned char id_swz[] = {
      PIPE_SWIZZLE_X,""", """   unsigned sweet_preloaded = 0, sweet_valid = 0;   /* ios-sweet air17 */
   static const unsigned char id_swz[] = {
      PIPE_SWIZZLE_X,""")


AIR18_DRAW_FIELDS = (
    "\tconst float *viewport;\n\tconst unsigned *scissor;\n};",
    "\tconst float *viewport;\n\tconst unsigned *scissor;\n\n"
    "\t/* ios-sweet air18 (appended, in both copies): each colour attachment's own load action at the pass's first\n"
    "\t * draw. Not 0: bit i clears attachment i to sweet_clear[i], in place of clear_color for the colour\n"
    "\t * attachments (depth and stencil as before). */\n"
    "\tunsigned sweet_clear_mask;\n\tfloat sweet_clear[8][4];\n};")


def air18_draw_fields(header):
    """air18: the two fields appended to struct rwa_draw, the same in the plug-in's copy and the library's."""
    sub_once(header, AIR18_DRAW_FIELDS[0], AIR18_DRAW_FIELDS[1])


def air20_mesa(tree):
    """air20 (2026-12-13): three of HakiOS-MTK's AIR front-end fixes of 14-16 November (mali-native 157adaa, 5c1d6bd),
    found on the same Mali-G52 and Mesa when CoreAnimation 27's draws through its uber-shader fixed_vert_lph_spc made
    no pixel. On 16.7 here the pipelines CoreAnimation does not find in Apple's pipeline library are built from that
    same uber-shader with its function constants by our compiler library (41 of 137 recipes: TcimBvcm, TcimBpld,
    TmuaA2S1, TmuaA2Xhf_IsrcM1, Tc33A2S1Xhf_Idst...) -- the vibrant layers, the S1 groups and the M1 masks, i.e. the
    Control Center's glyphs and the widgets' ring, missing in every configuration while the fetch works (air16/17) and
    the warm-up is not it (rwm_warm=0, 13 December).
    1. compact_vertex_inputs (air_metal.c, 5c1d6bd): a vertex input the constants turn off keeps its driver_location,
       Panfrost writes util_bitcount(inputs_read) attribute descriptors (elements 0..N-1, pan_cmdstream.c
       panfrost_emit_vertex_data, attributes_read_count) while Bifrost's LD_ATTR indexes them by the input's base:
       with a hole the later inputs (the colour) are read from past the table. The read inputs are renumbered without
       holes and the elements follow. air.args "air_nocompact=1": off. "air20: vertex inputs of ..." says each one
       that had a hole (first 40).
    2. scalar_known folds a phi whose sources are all known and equal and a select whose condition is known (5c1d6bd):
       the uber-shader computes its predicates through them.
    3. an output whose air.function_constant predicate the constants make false is not written (157adaa: Metal's
       meaning; on 27 a [[point_size]] written as 0 made the Mali draw nothing). air.args "air_nopred=1": off.
       "air20: output N of ENTRY switched off" for the first 40."""
    dst = os.path.join(tree, 'src', 'compiler', 'air')
    ap = os.path.join(dst, 'air_private.h')
    sub_once(ap, """      unsigned index;         /* dual-source index */
      nir_variable *var;
   } *outputs;""", """      unsigned index;         /* dual-source index */
      nir_variable *var;
      const struct air_value *predicate;   /* ios-sweet air20: its air.function_constant global, or NULL */
   } *outputs;""")
    a2n = os.path.join(dst, 'air_to_nir.c')
    # 2. scalar_known: phi and select
    sub_once(a2n, """   if (d->parent_instr->type == nir_instr_type_load_const) {
      *out = nir_instr_as_load_const(d->parent_instr)->value[0];
      return true;
   }
   if (d->parent_instr->type != nir_instr_type_alu)
      return false;
   nir_alu_instr *alu = nir_instr_as_alu(d->parent_instr);
   const nir_op_info *info = &nir_op_infos[alu->op];
   if (info->output_size != 0 || info->num_inputs > 4)
      return false;
""", """   if (d->parent_instr->type == nir_instr_type_load_const) {
      *out = nir_instr_as_load_const(d->parent_instr)->value[0];
      return true;
   }
   /* ios-sweet air20 (HakiOS-MTK 5c1d6bd): a phi whose every source is known and the same -- the branch that decided
    * between them was itself known, so only the side taken was translated (the uber-shader's static initializer
    * computes its predicates through one) */
   if (d->parent_instr->type == nir_instr_type_phi) {
      nir_phi_instr *phi = nir_instr_as_phi(d->parent_instr);
      bool have = false;
      nir_const_value first = { 0 };
      nir_foreach_phi_src(src, phi) {
         nir_const_value v;
         if (!scalar_known(src->src.ssa, &v, depth + 1))
            return false;
         if (have && memcmp(&v, &first, sizeof(v)) != 0)
            return false;
         first = v;
         have = true;
      }
      if (!have)
         return false;
      *out = first;
      return true;
   }
   if (d->parent_instr->type != nir_instr_type_alu)
      return false;
   nir_alu_instr *alu = nir_instr_as_alu(d->parent_instr);
   const nir_op_info *info = &nir_op_infos[alu->op];
   /* ios-sweet air20 (5c1d6bd): a choice whose condition is known is the side it chooses */
   if ((alu->op == nir_op_bcsel || alu->op == nir_op_b32csel) && alu->src[0].src.ssa->num_components >= 1) {
      nir_const_value cond;
      if (!scalar_known_component(alu->src[0].src.ssa, alu->src[0].swizzle[0], &cond, depth + 1))
         return false;
      bool taken = alu->src[0].src.ssa->bit_size == 1 ? cond.b : cond.u32 != 0;
      unsigned k = taken ? 1 : 2;
      return scalar_known_component(alu->src[k].src.ssa, alu->src[k].swizzle[0], out, depth + 1);
   }
   if (info->output_size != 0 || info->num_inputs > 4)
      return false;
""")
    # 3. output predicates
    sub_once(a2n, """   c->outputs[field].location = location;
   c->outputs[field].index = index;
   c->outputs[field].var = var;
   return true;
}
""", """   c->outputs[field].location = location;
   c->outputs[field].index = index;
   c->outputs[field].var = var;
   /* ios-sweet air20 (157adaa): `!{!"air.function_constant", !{ptr @__metal_implicit_fc_pred_N, !"bool", !"name"},
    * !"air.render_target", ...}` -- the predicate global, read at the return */
   {
      const struct air_md *fc = md_key_node(node, "air.function_constant");
      c->outputs[field].predicate =
         fc && fc->num_ops && fc->ops[0] && fc->ops[0]->kind == AIR_MD_VALUE ? fc->ops[0]->value : NULL;
   }
   return true;
}
""")
    sub_once(a2n, "/* -- instructions ------------------------------------------------------- */\n", r"""/* ios-sweet air20: whether /var/sweet/air.args names `needle` (read once a process per needle's caller) */
static bool
sweet_air20_arg(const char *needle)
{
   char text[1024] = "";
   FILE *f = fopen("/var/sweet/air.args", "r");

   if (f != NULL) {
      size_t n = fread(text, 1, sizeof(text) - 1, f);

      text[n] = '\0';
      fclose(f);
   }
   return strstr(text, needle) != NULL;
}

/*
 * ios-sweet air20 (HakiOS-MTK 157adaa): whether an output whose air.function_constant predicate the pipeline's
 * constants make FALSE -- such an output is not written at all, which is Metal's meaning of the predicate. The
 * predicate global is stored by the static initializer with constants only, so a load of it folds (init_stores, and
 * scalar_known through a phi or a select); one that does not fold is written, as before. air.args "air_nopred=1": off.
 */
static bool
output_switched_off(struct air_ctx *c, unsigned field)
{
   static int off = -1;
   const struct air_value *pred = c->outputs[field].predicate;

   if (off < 0)
      off = sweet_air20_arg("air_nopred=1") ? 1 : 0;
   if (!pred || off)
      return false;
   struct air_val *p = air_get(c, pred);
   if (!p || p->kind != AIR_VAL_PTR || !p->ptr.pointee)
      return false;
   nir_def *v = air_load_ptr(c, p->ptr, p->ptr.pointee, 1);
   bool known = v && v->num_components == 1 && nir_src_is_const(nir_src_for_ssa(v));
   bool switched = known && nir_src_as_uint(nir_src_for_ssa(v)) == 0;

   if (switched) {
      extern void sweet_air_line(const char *text, size_t len);
      static unsigned said;

      if (said++ < 40) {
         char line[200];
         int n = snprintf(line, sizeof(line), "air20: output %u (location %u) of %s switched off by its function constant",
                          field, c->outputs[field].location, c->info && c->info->entry_point ? c->info->entry_point : "?");
         if (n > 0)
            sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      }
   }
   return switched;
}

/* -- instructions ------------------------------------------------------- */
""")
    sub_once(a2n, """         if (!v->elems[i] || v->elems[i]->kind != AIR_VAL_SSA)
            continue; /* a field left undef is a target nothing writes */
         store_output(c, c->outputs[i].var, v->elems[i]->def);""", """         if (!v->elems[i] || v->elems[i]->kind != AIR_VAL_SSA)
            continue; /* a field left undef is a target nothing writes */
         if (output_switched_off(c, i))
            continue; /* ios-sweet air20: its predicate is false, Metal does not write it */
         store_output(c, c->outputs[i].var, v->elems[i]->def);""")
    # 1. compact vertex inputs
    am = os.path.join(dst, 'air_metal.c')
    sub_once(am, """static void *
make_stage_cso(struct rwa_device *device, nir_shader *nir, struct air_shader_info *info,
               char *why, size_t why_size)
{
   nir_shader *clone = nir_shader_clone(NULL, nir);
   if (!clone) {
      say(why, why_size, "out of memory compiling a shader stage");
      return NULL;
   }
   finalize_for_gallium(clone, device->screen);
""", r"""/*
 * ios-sweet air20 (HakiOS-MTK 5c1d6bd): a vertex stage's inputs numbered without holes, the ones it reads 0, 1, 2...
 * in the order of their old numbers; remap[old] is the new number, or -1 for an input nothing reads. Returns how
 * many are read. The driver_locations are AIR's argument order with the module's unused arguments skipped, but an
 * argument a function constant turns off is only dead once the constants have folded, and keeps its number.
 * Panfrost writes one attribute descriptor for each input the stage reads -- util_bitcount(inputs_read) of them,
 * elements 0 to N-1 -- while Bifrost's LD_ATTR takes the input's base as the descriptor's index: with a hole, the
 * inputs after it are read from past the table.
 */
static unsigned
compact_vertex_inputs(nir_shader *nir, int remap[16])
{
   bool read[16] = { false };
   unsigned n = 0;

   for (unsigned i = 0; i < 16; i++)
      remap[i] = -1;
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
            if (in->intrinsic == nir_intrinsic_load_input && nir_intrinsic_base(in) < 16)
               read[nir_intrinsic_base(in)] = true;
            /* not lowered yet (Panfrost lowers its own I/O): the variable's driver_location */
            if (in->intrinsic == nir_intrinsic_load_deref) {
               nir_variable *var = nir_intrinsic_get_var(in, 0);
               if (var && var->data.mode == nir_var_shader_in && var->data.driver_location < 16)
                  read[var->data.driver_location] = true;
            }
         }
      }
   }
   for (unsigned i = 0; i < 16; i++)
      if (read[i])
         remap[i] = (int)n++;
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
            if (in->intrinsic == nir_intrinsic_load_input && nir_intrinsic_base(in) < 16)
               nir_intrinsic_set_base(in, (unsigned)remap[nir_intrinsic_base(in)]);
         }
      }
      nir_metadata_preserve(impl, nir_metadata_all);
   }
   nir_foreach_shader_in_variable(var, nir) {
      if (var->data.driver_location < 16) {
         int to = remap[var->data.driver_location];
         var->data.driver_location = to >= 0 ? (unsigned)to : n + var->data.driver_location;
      }
   }
   nir->num_inputs = n;
   return n;
}

static void *make_stage_cso_remap(struct rwa_device *device, nir_shader *nir, struct air_shader_info *info,
                                  int *remap, char *why, size_t why_size);

static void *
make_stage_cso(struct rwa_device *device, nir_shader *nir, struct air_shader_info *info,
               char *why, size_t why_size)
{
   return make_stage_cso_remap(device, nir, info, NULL, why, why_size);
}

static void *
make_stage_cso_remap(struct rwa_device *device, nir_shader *nir, struct air_shader_info *info,
                     int *remap, char *why, size_t why_size)
{
   nir_shader *clone = nir_shader_clone(NULL, nir);
   if (!clone) {
      say(why, why_size, "out of memory compiling a shader stage");
      return NULL;
   }
   finalize_for_gallium(clone, device->screen);
   if (remap && clone->info.stage == MESA_SHADER_VERTEX) {   /* ios-sweet air20 */
      bool progress;
      do {
         progress = false;
         NIR_PASS(progress, clone, nir_copy_prop);
         NIR_PASS(progress, clone, nir_opt_dce);
      } while (progress);
      compact_vertex_inputs(clone, remap);
      nir_shader_gather_info(clone, nir_shader_get_entrypoint(clone));
   }
""")
    sub_once(am, """   render->vs_cso = make_stage_cso(device, vs, render->generated_vertex ? NULL : &render->vinfo,
                                   why, why_size);
""", r"""   /* ios-sweet air20 (HakiOS-MTK 5c1d6bd): the read vertex inputs renumbered without holes, the elements following
    * them; air.args "air_nocompact=1": off */
   int vremap[16];
   static int nocompact = -1;
   if (nocompact < 0) {
      char args[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         size_t n = fread(args, 1, sizeof(args) - 1, f);

         args[n] = '\0';
         fclose(f);
      }
      nocompact = strstr(args, "air_nocompact=1") != NULL;
   }
   render->vs_cso = make_stage_cso_remap(device, vs, render->generated_vertex ? NULL : &render->vinfo,
                                         render->generated_vertex || nocompact ? NULL : vremap, why, why_size);
   if (render->generated_vertex || nocompact)
      for (unsigned i = 0; i < 16; i++)
         vremap[i] = (int)i;
   if (render->vs_cso && !render->generated_vertex && render->vstate.count) {
      struct rwa_vertex_state old_state = render->vstate;
      unsigned count = 0;
      bool hole = false;

      for (unsigned i = 0; i < old_state.count && i < 16; i++) {
         if (vremap[i] != (int)i)
            hole = true;
         if (vremap[i] < 0)
            continue;
         render->vstate.element[vremap[i]] = old_state.element[i];
         render->vstate.attribute[vremap[i]] = old_state.attribute[i];
         count = MAX2(count, (unsigned)vremap[i] + 1);
      }
      render->vstate.count = count;
      if (hole) {
         extern void sweet_air_line(const char *text, size_t len);
         static unsigned said;

         if (said++ < 40) {
            char line[200];
            int n = snprintf(line, sizeof(line), "air20: vertex inputs of %s had a hole: %u elements now, %u before "
                             "(remap %d %d %d %d %d %d)",
                             render->vinfo.entry_point ? render->vinfo.entry_point : "?", count, old_state.count,
                             vremap[0], vremap[1], vremap[2], vremap[3], vremap[4], vremap[5]);
            if (n > 0)
               sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
         }
      }
   }
""")
    print("patch-air mesa: air20 in (vertex inputs without holes, phi/select folding, outputs switched off by their constants)")


def air24_mesa(tree):
    """air24 (2026-12-13): MTLPrimitiveTypeLine drawn as the rectangles the lines cover. air23's draw log (air_fetch30):
    every draw of the shape pipelines ...Tcma...Lln... -- Control Center's glyphs, the battery ring -- is primitive 1,
    LINES, 14 to 1536 vertices: CoreAnimation's spans, horizontal one-pixel lines with both ends on pixel centres
    ((0.5, 199.5) -> (1.5, 199.5)), the coverage in the vertex alpha, added up. On the Mali they drew nothing: the
    rasterizer state this library made had no line_width (0; panfrost puts rast->line_width into the primitive size),
    and the GL path showed in November that even at width 1 the Mali leaves these spans out (fix38: the ring and the
    charging glyph came back once each line was drawn as two triangles). So, as fix38: each line becomes the rectangle
    it covers -- end to end, half a pixel either side, measured through the vertex stage's matrix ([[buffer(2)]] of
    fixed_vert_lph_spc, 2D) and the target's size -- uploaded through the context's stream uploader and drawn as
    triangles with the same vertex records (colour and all). Refused (drawn as lines, said): another vertex stage,
    attributes from two streams, no float2 position at attribute 0, perspective, instancing. line_width 1 as well.
    air.args "air_linequads=0": lines as before."""
    am = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')
    sub_once(am, "         .multisample = samples > 1 });\n",
             "         .multisample = samples > 1, .line_width = 1.0f });   /* ios-sweet air24: Metal's lines are 1 px */\n")
    sub_once(am, "         .multisample = samples > 1, .scissor = 1 });\n",
             "         .multisample = samples > 1, .scissor = 1, .line_width = 1.0f });   /* ios-sweet air24 */\n")
    sub_once(am, """int
rwa_render_draw(struct rwa_render *render, const struct rwa_draw *draw,
                char *why, size_t why_size)
{""", """#ifdef SWEET_IOS
#include <math.h>
#include "util/u_upload_mgr.h"

/* ios-sweet air24 (tools/air/README.md "air24"): a draw of MTLPrimitiveTypeLine as the rectangles its lines cover; the
 * vertex count of the triangles that replace them (the stream at vbs[k] replaced), or 0: drawn as lines */
static int sweet_air24_on = -1;

static unsigned
sweet_air24_lines_as_quads(struct rwa_device *device, const struct rwa_render *render, const struct rwa_draw *draw,
                           unsigned index_size, struct pipe_vertex_buffer *vbs, unsigned nvb)
{
   extern void sweet_air_line(const char *text, size_t len);
   static unsigned said, refused_said, done;
   char line[320];
   const char *no = NULL;
   int n;

   if (draw->primitive != 1)
      return 0;
   if (sweet_air24_on < 0) {
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");
      if (f) {
         size_t got = fread(text, 1, sizeof(text) - 1, f);
         text[got] = 0;
         fclose(f);
      }
      sweet_air24_on = strstr(text, "air_linequads=0") == NULL;
   }
   if (!sweet_air24_on)
      return 0;

   const struct rwa_vertex_state *vst = &render->vstate;
   const char *entry = render->vinfo.entry_point;
   int pos = -1;
   unsigned k = ~0u;
   for (unsigned e = 0; e < vst->count; e++) {
      if (k == ~0u)
         k = vst->element[e].vertex_buffer_index;
      else if (vst->element[e].vertex_buffer_index != k)
         no = "attributes from more than one stream";
      if (vst->attribute[e] == 0 && vst->element[e].src_format == PIPE_FORMAT_R32G32_FLOAT)
         pos = (int)e;
   }
   unsigned W = 0, H = 0;
   if (draw->color_count && draw->color && draw->color[0] && draw->color[0]->res) {
      W = draw->color[0]->res->width0;
      H = draw->color[0]->res->height0;
   }
   float m[16] = { 0 };
   if (!no && (render->generated_vertex || !entry || !strstr(entry, "fixed_vert_lph")))
      no = "a vertex stage whose matrix this does not know";
   if (!no && (pos < 0 || k == ~0u))
      no = "no float2 position at attribute 0";
   if (!no && (k >= nvb || k >= draw->vertex_stream_count || !draw->vertex_streams ||
               !draw->vertex_streams[k].buffer || !draw->vertex_streams[k].buffer->map || !vst->stride[k] ||
               vst->element[pos].src_offset + 8 > vst->stride[k]))
      no = "its stream is not mapped";
   if (!no && (!W || !H))
      no = "no colour target";
   if (!no && draw->instance_count > 1)
      no = "instanced";
   if (!no && (draw->vertex_count < 2 || draw->vertex_count / 2 > 65536))
      no = "a line count out of range";
   if (!no) {
      struct rwa_buffer *mb = draw->vertex.buffers && draw->vertex.buffer_count > 2 ? draw->vertex.buffers[2] : NULL;
      size_t off = draw->vertex_buffer_table && draw->vertex_buffer_table_count > 2
                      ? draw->vertex_buffer_table[2].offset : 0;
      if (!mb || !mb->map || off + sizeof(m) > mb->size)
         no = "no matrix at buffer 2";
      else
         memcpy(m, (const uint8_t *)mb->map + off, sizeof(m));
   }
   /* object units to pixels: px = (m0 x + m4 y + m12 + 1) W/2, py = (1 - (m1 x + m5 y + m13)) H/2, w = 1 */
   float a = 0, b = 0, c = 0, d = 0, det = 0;
   if (!no) {
      if (fabsf(m[3]) > 1e-6f || fabsf(m[7]) > 1e-6f || fabsf(m[15] - 1.0f) > 1e-6f) {
         no = "a matrix with perspective";
      } else {
         a = m[0] * (float)W * 0.5f;
         c = m[4] * (float)W * 0.5f;
         b = -m[1] * (float)H * 0.5f;
         d = -m[5] * (float)H * 0.5f;
         det = a * d - b * c;
         if (!(fabsf(det) > 1e-12f))
            no = "a matrix that is not invertible";
      }
   }
   if (no) {
      if (refused_said < 8) {
         refused_said++;
         n = snprintf(line, sizeof(line), "air24: the lines of %s drawn as lines: %s",
                      render->sweet_label[0] ? render->sweet_label : (entry ? entry : "?"), no);
         if (n > 0)
            sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      }
      return 0;
   }

   const struct rwa_vertex_stream *st = &draw->vertex_streams[k];
   const unsigned stride = vst->stride[k];
   const unsigned posoff = vst->element[pos].src_offset;
   const unsigned lines = draw->vertex_count / 2;
   const uint8_t *src = (const uint8_t *)st->buffer->map + st->offset;
   const size_t have = st->buffer->size - MIN2(st->buffer->size, st->offset);
   const uint8_t *idx = index_size && draw->index_buffer
                           ? (const uint8_t *)rwa_buffer_map(draw->index_buffer) + draw->index_buffer_offset : NULL;
   struct pipe_context *pipe = device->pipe;
   struct pipe_resource *res = NULL;
   unsigned upoff = 0, made = 0;

   /* ios-sweet air55: CoreAnimation's spans as they are (no indices, records of 16 bytes with the position first, a matrix
    * without rotation, level lines): the vertices the loop below makes, written once and straight into the upload buffer */
   if (!index_size && stride == 16 && posoff == 0 && b == 0.0f && c == 0.0f && pipe->stream_uploader &&
       ((size_t)draw->vertex_start + 2 * (size_t)lines) * 16 <= have) {
      struct span_vertex { float x, y; uint64_t rest; } *to = NULL;
      const uint8_t *from = src + (size_t)draw->vertex_start * 16;
      const float half = a * 0.5f / det;
      bool level = true;

      u_upload_alloc(pipe->stream_uploader, 0, lines * 6 * 16, 64, &upoff, &res, (void **)&to);
      for (unsigned i = 0; res && to && i < lines; i++) {
         struct span_vertex va, vb;
         memcpy(&va, from + (size_t)i * 32, 16);
         memcpy(&vb, from + (size_t)i * 32 + 16, 16);
         if (va.y != vb.y) {
            level = false;
            break;
         }
         const float dx = a * (vb.x - va.x);
         if (!(fabsf(dx) > 1e-6f))
            continue;
         const float up = dx > 0.0f ? half : -half;
         const struct span_vertex a0 = { va.x, va.y + up, va.rest }, a1 = { va.x, va.y - up, va.rest };
         const struct span_vertex b0 = { vb.x, vb.y + up, vb.rest }, b1 = { vb.x, vb.y - up, vb.rest };
         struct span_vertex *v = to + (size_t)made * 6;
         v[0] = a0;
         v[1] = a1;
         v[2] = b0;
         v[3] = a1;
         v[4] = b1;
         v[5] = b0;
         made++;
      }
      if (res)
         u_upload_unmap(pipe->stream_uploader);
      if (!to || !level || !made) {
         pipe_resource_reference(&res, NULL);
         made = 0;
      }
   }

   uint8_t *out = res ? NULL : malloc((size_t)lines * 6 * stride);
   if (!res && !out)
      return 0;
   for (unsigned i = 0; !res && i < lines; i++) {
      unsigned v[2];
      for (unsigned j = 0; j < 2; j++) {
         unsigned at = 2 * i + j;
         if (idx) {
            unsigned u;
            if (index_size == 2) {
               uint16_t h16;
               memcpy(&h16, idx + (size_t)at * 2, 2);
               u = h16;
            } else {
               uint32_t w32;
               memcpy(&w32, idx + (size_t)at * 4, 4);
               u = w32;
            }
            v[j] = (unsigned)((int)u + draw->base_vertex);
         } else {
            v[j] = draw->vertex_start + at;
         }
      }
      if ((size_t)v[0] * stride + stride > have || (size_t)v[1] * stride + stride > have)
         continue;
      const uint8_t *ra = src + (size_t)v[0] * stride, *rb = src + (size_t)v[1] * stride;
      float pa[2], pb[2];
      memcpy(pa, ra + posoff, 8);
      memcpy(pb, rb + posoff, 8);
      /* in pixels: the line's direction, and half a pixel across it */
      float dx = a * (pb[0] - pa[0]) + c * (pb[1] - pa[1]);
      float dy = b * (pb[0] - pa[0]) + d * (pb[1] - pa[1]);
      float len = sqrtf(dx * dx + dy * dy);
      if (!(len > 1e-6f))
         continue;
      float nx = -dy / len * 0.5f, ny = dx / len * 0.5f;
      /* back to the vertex's own units through the inverse of [[a c] [b d]] */
      float ox = (d * nx - c * ny) / det, oy = (-b * nx + a * ny) / det;
      const uint8_t *rec[6] = { ra, ra, rb, ra, rb, rb };
      const float *pt[6] = { pa, pa, pb, pa, pb, pb };
      static const float sgn[6] = { 1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f };
      for (unsigned q = 0; q < 6; q++) {
         uint8_t *dst = out + ((size_t)made * 6 + q) * stride;
         float np[2] = { pt[q][0] + sgn[q] * ox, pt[q][1] + sgn[q] * oy };
         memcpy(dst, rec[q], stride);
         memcpy(dst + posoff, np, 8);
      }
      made++;
   }

   if (!res && made && pipe->stream_uploader) {
      u_upload_data(pipe->stream_uploader, 0, (unsigned)((size_t)made * 6 * stride), 64, out, &upoff, &res);
      u_upload_unmap(pipe->stream_uploader);
   }
   free(out);
   if (!res)
      return 0;
   pipe_resource_reference(&vbs[k].buffer.resource, NULL);
   vbs[k].buffer.resource = res;    /* the uploader's reference, handed to set_vertex_buffers */
   vbs[k].buffer_offset = upoff;
   done++;
   if (said < 8 || (done & 4095) == 0) {
      said++;
      n = snprintf(line, sizeof(line), "air24: %s: %u lines drawn as %u triangles (stride %u, target %ux%u)%s%u so far",
                   render->sweet_label[0] ? render->sweet_label : (entry ? entry : "?"), lines, made * 2, stride, W, H,
                   "; draws converted ", done);
      if (n > 0)
         sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
   }
   return made * 6;
}
#endif

int
rwa_render_draw(struct rwa_render *render, const struct rwa_draw *draw,
                char *why, size_t why_size)
{""")
    sub_once(am, """   pipe->bind_vertex_elements_state(pipe, render->velem);
   pipe->set_vertex_buffers(pipe, nvb, vbs);
""", """#ifdef SWEET_IOS
   const unsigned sweet_quads = vst->count ? sweet_air24_lines_as_quads(device, render, draw, index_size, vbs, nvb) : 0;
#endif
   pipe->bind_vertex_elements_state(pipe, render->velem);
   pipe->set_vertex_buffers(pipe, nvb, vbs);
""")
    sub_once(am, """      struct pipe_draw_start_count_bias sc = {
         .start = index_size ? index_start : draw->vertex_start,
         .count = draw->vertex_count,
         .index_bias = index_size ? draw->base_vertex : 0,
      };
""", """      struct pipe_draw_start_count_bias sc = {
         .start = index_size ? index_start : draw->vertex_start,
         .count = draw->vertex_count,
         .index_bias = index_size ? draw->base_vertex : 0,
      };
#ifdef SWEET_IOS
      if (sweet_quads) {   /* ios-sweet air24: the lines' rectangles, uploaded in place of the stream */
         info.mode = MESA_PRIM_TRIANGLES;
         info.index_size = 0;
         info.index.resource = NULL;
         info.min_index = 0;
         info.max_index = sweet_quads - 1;
         sc.start = 0;
         sc.count = sweet_quads;
         sc.index_bias = 0;
      }
#endif
""")
    print("patch-air mesa: air24 in (MTLPrimitiveTypeLine drawn as the rectangles the lines cover; line width 1)")


def air23_mesa(tree):
    """air23 (2026-12-13): air.args "air_drawlog=WORD1,WORD2" -- the draws of the pipelines whose label holds one of the
    words, as the library sends them to panfrost: primitive, counts, index range, target, viewport and scissor, the
    vertex stage's matrix (buffer 2, as fixed_vert_lph_spc reads it) and the first six vertices decoded with their clip
    position (c0*x + c1*y + c3). air22's NIR of the shape pipelines Tcma...Lln (Control Center's glyphs, the battery
    ring) is a colour per vertex, premultiplied, and a matrix: so what is missing is in the vertices or the draws, and
    this says which. 2000 lines a process, a draw like one already said (label, primitive, counts) skipped."""
    am = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')
    sub_once(am, """struct rwa_render *
rwa_render_create(struct rwa_device *device,""", """#ifdef SWEET_IOS
/* ios-sweet air23: air.args "air_drawlog=WORD1,WORD2" (tools/air/README.md "air23") */
static int sweet_air23_on = -1;
static char sweet_air23_words[256];

static bool
sweet_air23_wanted(const char *label)
{
   if (sweet_air23_on < 0) {
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      sweet_air23_on = 0;
      if (f) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);
         text[n] = 0;
         fclose(f);
      }
      const char *at = strstr(text, "air_drawlog=");
      if (at) {
         at += 12;
         size_t n = strcspn(at, " \\t\\r\\n");
         if (n >= sizeof(sweet_air23_words))
            n = sizeof(sweet_air23_words) - 1;
         memcpy(sweet_air23_words, at, n);
         sweet_air23_words[n] = 0;
         sweet_air23_on = n > 0;
      }
   }
   if (!sweet_air23_on || !label || !label[0])
      return false;
   for (const char *w = sweet_air23_words; *w;) {
      size_t len = strcspn(w, ",");
      if (len > 0 && len < 64) {
         char word[64];
         memcpy(word, w, len);
         word[len] = 0;
         if (strstr(label, word))
            return true;
      }
      w += len;
      if (*w == ',')
         w++;
   }
   return false;
}

static int
sweet_air23_value(char *out, size_t room, enum pipe_format fmt, const uint8_t *p)
{
   float f[4];
   uint16_t h[4];

   switch (fmt) {
   case PIPE_FORMAT_R32G32_FLOAT:
      memcpy(f, p, 8);
      return snprintf(out, room, "(%g %g)", f[0], f[1]);
   case PIPE_FORMAT_R32G32B32_FLOAT:
      memcpy(f, p, 12);
      return snprintf(out, room, "(%g %g %g)", f[0], f[1], f[2]);
   case PIPE_FORMAT_R32G32B32A32_FLOAT:
      memcpy(f, p, 16);
      return snprintf(out, room, "(%g %g %g %g)", f[0], f[1], f[2], f[3]);
   case PIPE_FORMAT_R16G16_FLOAT:
      memcpy(h, p, 4);
      return snprintf(out, room, "(%g %g)h", _mesa_half_to_float(h[0]), _mesa_half_to_float(h[1]));
   case PIPE_FORMAT_R16G16B16A16_FLOAT:
      memcpy(h, p, 8);
      return snprintf(out, room, "(%g %g %g %g)h", _mesa_half_to_float(h[0]), _mesa_half_to_float(h[1]),
                      _mesa_half_to_float(h[2]), _mesa_half_to_float(h[3]));
   default:
      return snprintf(out, room, "[fmt %u %02x%02x%02x%02x %02x%02x%02x%02x]", (unsigned)fmt, p[0], p[1], p[2], p[3],
                      p[4], p[5], p[6], p[7]);
   }
}

static void
sweet_air23_drawlog(const struct rwa_render *render, const struct rwa_draw *draw, unsigned index_size,
                    unsigned index_start, unsigned min_index, unsigned max_index, unsigned instances)
{
   extern void sweet_air_line(const char *text, size_t len);
   static unsigned lines, nseen;
   static uint32_t seen[512];
   char line[640];
   int n;

   if (lines >= 2000 || !sweet_air23_wanted(render->sweet_label))
      return;

   /* the first six vertices the draw reads, by its indices or from its start */
   unsigned first[6], nfirst = 0;
   const uint8_t *idx = index_size && draw->index_buffer
                           ? (const uint8_t *)rwa_buffer_map(draw->index_buffer) + draw->index_buffer_offset : NULL;
   for (unsigned j = 0; j < draw->vertex_count && nfirst < 6; j++) {
      unsigned v;
      if (idx) {
         if (index_size == 2) {
            uint16_t u;
            memcpy(&u, idx + (size_t)j * 2, 2);
            v = u;
         } else {
            uint32_t u;
            memcpy(&u, idx + (size_t)j * 4, 4);
            v = u;
         }
         v = (unsigned)((int)v + draw->base_vertex);
      } else {
         v = draw->vertex_start + j;
      }
      first[nfirst++] = v;
   }

   /* a draw like one already said (label, primitive, counts) is not said again */
   uint32_t key = 0x811c9dc5u;
   for (const char *c = render->sweet_label; *c; c++)
      key = (key ^ (uint8_t)*c) * 0x01000193u;
   key = (key ^ draw->primitive) * 0x01000193u;
   key = (key ^ draw->vertex_count) * 0x01000193u;
   key = (key ^ index_size) * 0x01000193u;
   for (unsigned k = 0; k < nseen; k++)
      if (seen[k] == key)
         return;
   if (nseen < 512)
      seen[nseen++] = key;

   const struct pipe_resource *target = draw->color_count && draw->color && draw->color[0]
                                           ? draw->color[0]->res : NULL;
   char sc[64] = "none";
   if (draw->scissor)
      snprintf(sc, sizeof(sc), "%u,%u %ux%u", draw->scissor[0], draw->scissor[1], draw->scissor[2], draw->scissor[3]);
   n = snprintf(line, sizeof(line),
                "air23 %s: prim %u count %u start %u, index %u-byte from %u base %d range %u..%u, instances %u, "
                "target %ux%u fmt %u, viewport %g,%g %gx%g, scissor %s",
                render->sweet_label, draw->primitive, draw->vertex_count, draw->vertex_start, index_size, index_start,
                draw->base_vertex, min_index, max_index, instances, target ? target->width0 : 0,
                target ? target->height0 : 0, target ? (unsigned)target->format : 0,
                draw->viewport ? draw->viewport[0] : 0.0, draw->viewport ? draw->viewport[1] : 0.0,
                draw->viewport ? draw->viewport[2] : 0.0, draw->viewport ? draw->viewport[3] : 0.0, sc);
   if (n > 0) {
      sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      lines++;
   }

   /* the vertex stage's matrix: [[buffer(2)]], four columns (fixed_vert_lph_spc's load_ubo 2 at 0, 16, 32, 48) */
   float m[16] = { 0 };
   bool have_m = false;
   if (draw->vertex.buffers && draw->vertex.buffer_count > 2 && draw->vertex.buffers[2]) {
      struct rwa_buffer *mb = draw->vertex.buffers[2];
      size_t off = draw->vertex_buffer_table && draw->vertex_buffer_table_count > 2
                      ? draw->vertex_buffer_table[2].offset : 0;
      if (mb->map && off + sizeof(m) <= mb->size) {
         memcpy(m, (const uint8_t *)mb->map + off, sizeof(m));
         have_m = true;
      }
      n = snprintf(line, sizeof(line),
                   "air23   buffer 2 (%zu bytes, offset %zu): %g %g %g %g | %g %g %g %g | %g %g %g %g | %g %g %g %g",
                   mb->size, off, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12],
                   m[13], m[14], m[15]);
      if (n > 0) {
         sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
         lines++;
      }
   }

   /* the streams, and whether the last vertex the draw reads is inside each */
   const struct rwa_vertex_state *vst = &render->vstate;
   for (unsigned k = 0; vst->count && k < RWA_MAX_VERTEX_BUFFERS && k < draw->vertex_stream_count; k++) {
      if (!(vst->stream_mask & (1u << k)) || !draw->vertex_streams || !draw->vertex_streams[k].buffer)
         continue;
      const struct rwa_vertex_stream *st = &draw->vertex_streams[k];
      size_t need = st->offset + (size_t)(max_index + (index_size ? draw->base_vertex : 0)) * vst->stride[k] +
                    vst->bytes[k];
      n = snprintf(line, sizeof(line), "air23   stream %u: buffer of %zu bytes, offset %zu, stride %u, %zu needed%s", k,
                   st->buffer->size, st->offset, vst->stride[k], need, need > st->buffer->size ? " PAST ITS END" : "");
      if (n > 0) {
         sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
         lines++;
      }
   }

   /* the first vertices, each element decoded, and the clip position c0*x + c1*y + c3 */
   for (unsigned j = 0; j < nfirst; j++) {
      int at = snprintf(line, sizeof(line), "air23   v%u:", first[j]);
      float x = 0, y = 0;
      bool have_xy = false;
      for (unsigned e = 0; e < vst->count && at > 0 && at < (int)sizeof(line) - 80; e++) {
         const struct pipe_vertex_element *el = &vst->element[e];
         unsigned k = el->vertex_buffer_index;
         if (k >= draw->vertex_stream_count || !draw->vertex_streams || !draw->vertex_streams[k].buffer)
            continue;
         const struct rwa_vertex_stream *st = &draw->vertex_streams[k];
         size_t off = st->offset + (size_t)first[j] * vst->stride[k] + el->src_offset;
         if (!st->buffer->map || off + 16 > st->buffer->size) {
            at += snprintf(line + at, sizeof(line) - at, " a%u past the end", vst->attribute[e]);
            continue;
         }
         const uint8_t *p = (const uint8_t *)st->buffer->map + off;
         at += snprintf(line + at, sizeof(line) - at, " a%u ", vst->attribute[e]);
         at += sweet_air23_value(line + at, sizeof(line) - at, el->src_format, p);
         if (e == 0 && el->src_format == PIPE_FORMAT_R32G32_FLOAT) {
            memcpy(&x, p, 4);
            memcpy(&y, p + 4, 4);
            have_xy = true;
         }
      }
      if (have_m && have_xy && at > 0 && at < (int)sizeof(line) - 80)
         at += snprintf(line + at, sizeof(line) - at, " -> clip %g %g %g %g", m[0] * x + m[4] * y + m[12],
                        m[1] * x + m[5] * y + m[13], m[2] * x + m[6] * y + m[14], m[3] * x + m[7] * y + m[15]);
      if (at > 0) {
         sweet_air_line(line, (size_t)MIN2(at, (int)sizeof(line) - 1));
         lines++;
      }
   }
}
#endif

struct rwa_render *
rwa_render_create(struct rwa_device *device,""")
    sub_once(am, """      t4 = os_time_get_nano();
      sweet_air19_current_label = render->sweet_label[0] ? render->sweet_label : NULL;   /* ios-sweet air19 */
""", """#ifdef SWEET_IOS
      sweet_air23_drawlog(render, draw, index_size, index_start, min_index, max_index, instances);   /* ios-sweet air23 */
#endif
      t4 = os_time_get_nano();
      sweet_air19_current_label = render->sweet_label[0] ? render->sweet_label : NULL;   /* ios-sweet air19 */
""")
    print("patch-air mesa: air23 in (air_drawlog: the named pipelines' draws, their matrix and first vertices)")


def air22_mesa(tree):
    """air22 (2026-12-13): a texture's MTLTextureSwizzleChannels onto its sampler view (HakiOS-MTK 1bbe2d5, 15
    November: "until 15 November it was dropped, and CoreAnimation's images whose alpha is swizzled from One -- an
    opaque picture kept as BGRX -- read the X byte as their alpha"). The pin's plug-in answers -swizzle with the
    identity and drops what a descriptor asks. rwa_texture_set_swizzle (exported) is theirs; the plug-in finds it with
    dlsym (air22_plugin)."""
    am = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')
    sub_once(am, """    * frame */
   struct pipe_surface *rt;
};
""", """    * frame */
   struct pipe_surface *rt;

   /* ios-sweet air22 (HakiOS-MTK 1bbe2d5): MTLTextureSwizzleChannels as Gallium swizzles, for the sampler view */
   unsigned char sweet_swizzle[4];
   bool sweet_swizzled;
};
""")
    sub_once(am, """void
rwa_texture_destroy(struct rwa_texture *texture)
{
""", """/*
 * ios-sweet air22 (HakiOS-MTK 1bbe2d5): a texture's swizzle, MTLTextureSwizzleChannels' numbers (0 zero, 1 one,
 * 2 red, 3 green, 4 blue, 5 alpha) for red, green, blue and alpha, onto the sampler view it is read through; 0, or -1
 * for a channel that is none of these.
 */
__attribute__((visibility("default"))) int rwa_texture_set_swizzle(struct rwa_texture *t, const unsigned char channels[4]);
int
rwa_texture_set_swizzle(struct rwa_texture *t, const unsigned char channels[4])
{
   RWA_GUARD();
   static const unsigned char map[6] = { PIPE_SWIZZLE_0, PIPE_SWIZZLE_1, PIPE_SWIZZLE_X,
                                         PIPE_SWIZZLE_Y, PIPE_SWIZZLE_Z, PIPE_SWIZZLE_W };
   if (!t)
      return -1;
   for (unsigned i = 0; i < 4; i++)
      if (channels[i] > 5)
         return -1;
   for (unsigned i = 0; i < 4; i++)
      t->sweet_swizzle[i] = map[channels[i]];
   t->sweet_swizzled = !(channels[0] == 2 && channels[1] == 3 && channels[2] == 4 && channels[3] == 5);
   /* a view made before is made again at the next sample, with this */
   if (t->view)
      pipe_sampler_view_reference(&t->view, NULL);
   return 0;
}

void
rwa_texture_destroy(struct rwa_texture *texture)
{
""")
    sub_once(am, """            u_sampler_view_default_template(&tmpl, t->res, t->res->format);
""", """            u_sampler_view_default_template(&tmpl, t->res, t->res->format);
            if (t->sweet_swizzled) {      /* ios-sweet air22 */
               tmpl.swizzle_r = t->sweet_swizzle[0];
               tmpl.swizzle_g = t->sweet_swizzle[1];
               tmpl.swizzle_b = t->sweet_swizzle[2];
               tmpl.swizzle_a = t->sweet_swizzle[3];
            }
""")
    print("patch-air mesa: air22 in (texture swizzles onto their sampler views)")


def air21_mesa(tree):
    """air21 (2026-12-13): what HakiOS-MTK had to fix in the AIR front end when CoreAnimation's constants started to
    reach the uber-shader (157adaa, 14 November; 1bbe2d5, 15 November) -- with no constant (every air20 build) these
    paths were never translated, with real ones they are, and each was a refused pipeline (backboardd aborts) or an
    empty image there:
    1. a phi of pointers whose other edge a branch decided while translating never takes (fc_has_attachment_0 ?
       texture : null) is the taken side's value, not a refusal (157adaa, air_to_nir.c);
    2. a sample of the null texture gives zeros instead of a refusal: apply_color_opcode's switch samples
       `fc_has_lut_tex ? lut : null` and that case dies only when NIR folds the switch (157adaa, air_intrinsics.c);
    3. AIR 2.9's read_texture_2d (a vector and two words after the coordinate) read as level 0 when all zero
       (157adaa);
    4. a bias of NaN is no bias: without fc_has_lod_bias the uber-shader samples with bias(unused_lod_bias), a NaN,
       and the Mali returns zeros for it -- every icon and label empty on 27 (1bbe2d5, air_intrinsics.c);
    5. a `constant` buffer nothing was bound to reads zeros: the vertex stage reads a texture matrix for coordinates the
       fragment stage of the same pipeline never reads, which Metal drops and CoreAnimation does not bind (157adaa,
       air_metal.c check_bindings and bind_stage);
    6. air19's per-label line names every fragment texture slot (16), not 0-3: the uber pipelines' slots 0-3 were
       empty and the image was not seen."""
    dst = os.path.join(tree, 'src', 'compiler', 'air')
    tx = os.path.join(dst, 'air_to_nir.c')
    sub_once(tx, """ * a missing operand from a reachable block is a refusal and only an edge the
 * entry cannot reach at all is passed over.
 */
static bool
resolve_pointer_phi(struct air_ctx *c, const struct air_inst *in, const bool *reachable)
{
   struct air_val *first = NULL;
   for (unsigned k = 0; k < in->num_operands; k++) {
      if (!in->targets[k] || !reachable[in->targets[k]->index])
         continue;
""", """ * a missing operand from a reachable block is a refusal and only an edge the
 * entry cannot reach at all is passed over.
 *
 * Nor is an edge this translation never TAKES (ios-sweet air21, HakiOS-MTK 157adaa): a
 * branch on a function constant is decided while translating (scalar_known), and only its
 * taken side is translated. An operand from a block EARLIER in the order (a forward edge,
 * so that block's fate is settled) comes in over an edge that is never taken when that
 * block was left out or when its branch, decided now, went elsewhere -- and that operand is
 * skipped: `fc_has_attachment_0 ? texture : get_null_texture_2d()` as a phi, with the
 * window server's real constants. An operand from a LATER block comes in over a back edge
 * and is refused as before.
 */
#define AIR_BLOCK_NOT_TRANSLATED (-2)

/* whether `from`, translated with `only` (-1: every target; k: only target k), goes to block `to` */
static bool
edge_taken(const struct air_block *from, unsigned to, int only)
{
   const struct air_inst *term = from->num_insts ? from->insts[from->num_insts - 1] : NULL;

   for (unsigned t = 0; term && t < term->num_targets; t++)
      if (term->targets[t] && term->targets[t]->index == to && (only < 0 || only == (int)t))
         return true;
   return false;
}

static bool
resolve_pointer_phi(struct air_ctx *c, const struct air_inst *in, unsigned here, const bool *reachable,
                    const unsigned *position, const int *only_of)
{
   struct air_val *first = NULL;
   for (unsigned k = 0; k < in->num_operands; k++) {
      const struct air_block *from = in->targets[k];
      if (!from || !reachable[from->index])
         continue;
      if (position[from->index] < position[here] &&
          (only_of[from->index] == AIR_BLOCK_NOT_TRANSLATED ||
           !edge_taken(from, here, only_of[from->index])))
         continue;
""")
    sub_once(tx, """   for (unsigned oi = 0; oi < num_order; oi++)
      reachable[order[oi]] = true;
""", """   for (unsigned oi = 0; oi < num_order; oi++)
      reachable[order[oi]] = true;
   /* ios-sweet air21 (157adaa): where each block is in that order (unreachable ones last), and for a translated
    * block which of its targets it went to (-1 all of them): resolve_pointer_phi tells a never-taken edge by them */
   unsigned *position = ralloc_array(c->mem_ctx, unsigned, MAX2(f->num_blocks, 1));
   int *only_of = ralloc_array(c->mem_ctx, int, MAX2(f->num_blocks, 1));
   for (unsigned bi = 0; bi < f->num_blocks; bi++) {
      position[bi] = UINT_MAX;
      only_of[bi] = AIR_BLOCK_NOT_TRANSLATED;
   }
   for (unsigned oi = 0; oi < num_order; oi++)
      position[order[oi]] = oi;
""")
    sub_once(tx, "            if (!resolve_pointer_phi(c, in, reachable))\n",
             "            if (!resolve_pointer_phi(c, in, bi, reachable, position, only_of))\n")
    sub_once(tx, """      for (unsigned k = 0; k < term->num_targets; k++)
         if (term->targets[k] && (only < 0 || (int)k == only))
            live[term->targets[k]->index] = true;
""", """      for (unsigned k = 0; k < term->num_targets; k++)
         if (term->targets[k] && (only < 0 || (int)k == only))
            live[term->targets[k]->index] = true;
      only_of[bi] = only;
""")

    ti = os.path.join(dst, 'air_intrinsics.c')
    sub_once(ti, """static bool
texture_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n)
{
""", """/* ios-sweet air21 (HakiOS-MTK 157adaa): zeros of `t`, for what an access to the null texture gives (texture_op): a
 * sample's result is a struct as often as a vector (the value and its residency byte), so the aggregate is built
 * member by member; NULL for a type with a pointer in it */
static struct air_val *
null_texture_zero(struct air_ctx *c, const struct air_type *t)
{
   if (t->kind == AIR_TYPE_STRUCT || t->kind == AIR_TYPE_ARRAY) {
      unsigned n = t->kind == AIR_TYPE_STRUCT ? t->num_members : t->count;
      struct air_val *v = rzalloc(c->mem_ctx, struct air_val);
      v->kind = AIR_VAL_AGG;
      v->num_elems = n;
      v->elems = rzalloc_array(c->mem_ctx, struct air_val *, MAX2(n, 1));
      for (unsigned i = 0; i < n; i++)
         if (!(v->elems[i] = null_texture_zero(c, t->kind == AIR_TYPE_STRUCT ? t->members[i]
                                                                              : t->elem)))
            return NULL;
      return v;
   }
   if (t->kind == AIR_TYPE_POINTER || t->kind == AIR_TYPE_VOID)
      return NULL;
   return air_val_ssa(c, nir_imm_zero(&c->b, air_nir_components(t), air_nir_bit_size(c, t)));
}

static bool
texture_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n)
{
""")
    sub_once(ti, """   if (tex.binding == AIR_NULL_TEXTURE_BINDING)
      return air_error(c, "intrinsic: air.%s of a null texture (texture2d<T>()) that the "
                          "pipeline's constants did not choose away", n->part[0]);
""", """   /* ios-sweet air21 (HakiOS-MTK 157adaa): an access to the null texture (texture2d<T>()) gives zeros and a write
    * to it nothing. The uber-shader's apply_color_opcode is a switch over the colour program's opcode, translated
    * once as a function whose opcode is a parameter, and its 3D look-up case samples `fc_has_lut_tex ? lut : null`
    * -- dead only when the call is inlined with the constant opcode and NIR folds the switch, after this. */
   if (tex.binding == AIR_NULL_TEXTURE_BINDING) {
      const struct air_type *rt = in->base.type;
      if (!rt || rt->kind == AIR_TYPE_VOID)
         return true;
      struct air_val *zero = null_texture_zero(c, rt);
      if (!zero)
         return air_error(c, "intrinsic: air.%s of a null texture (texture2d<T>()) that the "
                             "pipeline's constants did not choose away, whose result has a "
                             "pointer in it", n->part[0]);
      air_note(c, "air.%s of the null texture is zeros: its branch dies when the "
                  "constants fold, or it reads nothing", n->part[0]);
      air_set(c, &in->base, zero);
      return true;
   }
""")
    sub_once(ti, """      which = nir_u2u32(&c->b, which);
      op = t.is_ms ? nir_texop_txf_ms : nir_texop_txf;
""", """      /* ios-sweet air21 (HakiOS-MTK 157adaa): AIR 2.9's form, a VECTOR after the coordinate and two words after it,
       * where 2.8 had the level alone; understood only for all three zero (a read of level 0) */
      if (which->num_components > 1 && !t.is_ms) {
         nir_def *w0 = in->num_operands > arg ? air_get_ssa(c, in->operands[arg]) : NULL;
         nir_def *w1 = in->num_operands > arg + 1 ? air_get_ssa(c, in->operands[arg + 1]) : NULL;
         if (!all_zero(which) || !w0 || !w1 || !all_zero(w0) || !all_zero(w1))
            return air_error(c, "intrinsic: air.%s with a %u-component argument after the "
                                "coordinate and two words after it, not all zero (AIR 2.9's "
                                "form, understood only for zeros)", n->part[0],
                             which->num_components);
         arg += 2;
         which = nir_imm_int(&c->b, 0);
      }
      which = nir_u2u32(&c->b, which);
      op = t.is_ms ? nir_texop_txf_ms : nir_texop_txf;
""")
    sub_once(ti, """      } else {
         bool level_is_zero = nir_src_is_const(nir_src_for_ssa(level)) &&
""", """      } else {
         /* ios-sweet air21 (HakiOS-MTK 1bbe2d5): a bias of NaN is "no bias". CoreAnimation's uber shaders say so on
          * purpose: without fc_has_lod_bias the bias is read from `unused_lod_bias`, a constant pair of NaNs, and
          * every image sample goes through sample(s, uv, bias(NaN)). Apple's GPU reads the base level for it; a Mali
          * takes the NaN into its LOD and returns zeros. The test is on the bits, which no fast-math folding takes
          * for "x != x is false". */
         if (!is_level && level->bit_size == 32) {
            if (nir_src_is_const(nir_src_for_ssa(level))) {
               if (isnan(nir_src_as_float(nir_src_for_ssa(level))))
                  level = nir_imm_float(&c->b, 0.0f);
            } else {
               nir_def *nan = nir_ult(&c->b, nir_imm_int(&c->b, 0x7f800000),
                                      nir_iand_imm(&c->b, level, 0x7fffffff));
               level = nir_bcsel(&c->b, nan, nir_imm_float(&c->b, 0.0f), level);
            }
         }
         bool level_is_zero = nir_src_is_const(nir_src_for_ssa(level)) &&
""")

    am = os.path.join(dst, 'air_metal.c')
    sub_once(am, """         struct rwa_buffer *b = mbuffer;

         if (!member) {
            if (r->index >= bindings->buffer_count || !bindings->buffers[r->index]) {""", """         struct rwa_buffer *b = mbuffer;

         if (!member) {
            /* ios-sweet air21 (HakiOS-MTK 157adaa): a `constant` buffer nothing was bound to reads zeros
             * (bind_stage), as an empty texture slot does -- the vertex stage reads a texture matrix for
             * coordinates the fragment stage of the same pipeline never reads, which Metal drops and
             * CoreAnimation does not bind. A `device` buffer may be written and is still refused. */
            if (r->kind == AIR_RESOURCE_CONSTANT_BUFFER &&
                (r->index >= bindings->buffer_count || !bindings->buffers[r->index]))
               break;
            if (r->index >= bindings->buffer_count || !bindings->buffers[r->index]) {""")
    sub_once(am, """            b = bindings->buffers[r->index];
            /* and Metal's own offset on it, which check_bindings has already judged */""", """            /* (NULL for a `constant` one nothing was bound to: check_bindings let it through; air21) */
            b = r->index < bindings->buffer_count ? bindings->buffers[r->index] : NULL;
            /* and Metal's own offset on it, which check_bindings has already judged */""")
    sub_once(am, """         size_t left = b->size - MIN2(b->size, boffset);
""", """         if (!b) {
            /* ios-sweet air21: nothing bound (check_bindings): zeros, of the size the shader declares */
            static const uint8_t zeros[65536];
            struct pipe_constant_buffer none = {
               .user_buffer = zeros,
               .buffer_size = r->size && r->size <= sizeof(zeros) ? r->size : 256,
            };
            pipe->set_constant_buffer(pipe, stage, r->index, false, &none);
            break;
         }
         size_t left = b->size - MIN2(b->size, boffset);
""")
    print("patch-air mesa: air21 in (pointer phis over never-taken edges, null-texture zeros, AIR 2.9 read, NaN bias 0, "
          "unbound constant buffers as zeros)")


def air19_mesa(tree):
    """air19 (2026-12-13): each pipeline once, by CoreAnimation's label, in the driver's own terms. air18's lines show
    CoreAnimation's passes here have two colour attachments (attachment 1 DontCare-loaded) and its labels say how they are
    used: "S1" pipelines draw into attachment 1 only (attachment 0's write mask 0), "M1"/"M0" ones read a mask from an
    attachment, TatcA2S1Xhf (attachment_clear_frag) clears attachment 1. Control Center's glyphs and the battery ring are
    missing in every configuration and the fetch itself works (air16/air17). So: which pipelines read and write which
    attachment, and with which textures, as Panfrost draws them.
    - air_metal.c: struct rwa_render.sweet_label, sweet_air19_label() (exported; the plug-in names each pipeline once)
      and sweet_air19_current_label, set before each draw_vbo;
    - pan_cmdstream.c panfrost_prepare_fs_state (v6/v7): "air19: LABEL: reads 0x.. writes 0x.., blend on 0x.. reads
      dest 0x.., N cbuf(s) F/F, textures f,f" once per label and combination (256)."""
    a = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')
    sub_once(a, "   struct rwa_vertex_state vstate;\n};\n", r"""   struct rwa_vertex_state vstate;
   char sweet_label[80];              /* ios-sweet air19: CoreAnimation's label, without its prefix */
};

/* ios-sweet air19: the label of the pipeline drawing now (Panfrost's per-pipeline lines, pan_cmdstream.c) */
const char *sweet_air19_current_label;

__attribute__((visibility("default"))) void sweet_air19_label(struct rwa_render *render, const char *label);
void
sweet_air19_label(struct rwa_render *render, const char *label)
{
   static const char prefix[] = "com.apple.coreanimation.draw.";

   if (render == NULL || label == NULL || render->sweet_label[0])
      return;
   if (strncmp(label, prefix, sizeof(prefix) - 1) == 0)
      label += sizeof(prefix) - 1;
   snprintf(render->sweet_label, sizeof(render->sweet_label), "%s", label);
}
""")
    sub_once(a, "      t4 = os_time_get_nano();\n      pipe->draw_vbo(pipe, &info, 0, NULL, &sc, 1);",
             "      t4 = os_time_get_nano();\n"
             "      sweet_air19_current_label = render->sweet_label[0] ? render->sweet_label : NULL;   /* ios-sweet air19 */\n"
             "      pipe->draw_vbo(pipe, &info, 0, NULL, &sc, 1);")
    cs = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_cmdstream.c')
    sub_once(cs, "         if (fs->info.fs.outputs_read) {  /* ios-sweet air16/air17: a draw whose shader reads its targets */\n",
             r"""         {  /* ios-sweet air19: each pipeline (CoreAnimation's label) once per combination */
            extern const char *sweet_air19_current_label;
            extern void sweet_air_line(const char *text, size_t len);
            static uint64_t seen[256];
            static unsigned nseen;
            const char *label = sweet_air19_current_label ? sweet_air19_current_label : "(unnamed)";
            const struct pipe_framebuffer_state *pfb = &ctx->pipe_framebuffer;
            uint32_t hash = 2166136261u;
            for (const char *c = label; *c; c++)
               hash = (hash ^ (uint8_t)*c) * 16777619u;
            const uint64_t key = (uint64_t)hash << 32 | (uint64_t)(fs->info.fs.outputs_read & 0xff) |
                                 (uint64_t)(fs->info.fs.outputs_written & 0xff) << 8 |
                                 (uint64_t)(ctx->blend->enabled_mask & 0xff) << 16 |
                                 (uint64_t)(ctx->blend->load_dest_mask & 0xf) << 24 | (uint64_t)(pfb->nr_cbufs & 0xf) << 28;
            bool fresh = nseen < 256;

            for (unsigned k = 0; fresh && k < nseen; k++)
               fresh = seen[k] != key;
            if (fresh) {
               char line[640], tex[320] = "none";   /* air21: 16 slots with their sizes */
               const unsigned nt = ctx->sampler_view_count[PIPE_SHADER_FRAGMENT];
               int at = 0;

               seen[nseen++] = key;
               for (unsigned t = 0; t < nt && t < 16 && at >= 0 && at < (int)sizeof(tex); t++) {
                  const struct panfrost_sampler_view *v = ctx->sampler_views[PIPE_SHADER_FRAGMENT][t];
                  /* air21: format:WxH -- a 1x1 of format 53 (RGBA8) is air_metal.c blank_view, an empty slot */
                  at += snprintf(tex + at, sizeof(tex) - at, "%s%u", t ? "," : "", v ? (unsigned)v->base.format : 0);
                  if (v && v->base.texture && at >= 0 && at < (int)sizeof(tex))
                     at += snprintf(tex + at, sizeof(tex) - at, ":%ux%u", (unsigned)v->base.texture->width0,
                                    (unsigned)v->base.texture->height0);
               }
               int n = snprintf(line, sizeof(line),
                                "air19: %s: reads 0x%x writes 0x%x, blend on 0x%x reads dest 0x%x, %u cbuf(s) %u/%u, "
                                "textures %s",
                                label, (unsigned)fs->info.fs.outputs_read, (unsigned)fs->info.fs.outputs_written,
                                (unsigned)ctx->blend->enabled_mask, (unsigned)ctx->blend->load_dest_mask, pfb->nr_cbufs,
                                pfb->nr_cbufs > 0 && pfb->cbufs[0] ? (unsigned)pfb->cbufs[0]->format : 0,
                                pfb->nr_cbufs > 1 && pfb->cbufs[1] ? (unsigned)pfb->cbufs[1]->format : 0, tex);
               if (n > 0)
                  sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
            }
         }
         if (fs->info.fs.outputs_read) {  /* ios-sweet air16/air17: a draw whose shader reads its targets */
""")
    print("patch-air mesa: air19 in (each pipeline by its label: reads, writes, blending, targets, textures)")


def air19_plugin(out):
    """air19, the plug-in's half: each bound pipeline's label handed to the compiler library once (sweet_air19_label)."""
    rh = os.path.join(out, 'metal', 'rwm.h')
    sub_once(rh, "void sweet_air18_pass(const unsigned long *values, unsigned n);\n",
             "void sweet_air18_pass(const unsigned long *values, unsigned n);\n"
             "/* ios-sweet air19: the pipeline's label to the compiler library's per-pipeline lines */\n"
             "void sweet_air19_bind(struct rwa_render *render, const char *label);\n")
    rc = os.path.join(out, 'metal', 'render.cpp')
    sub_once(rc, '#include <pthread.h>   /* ios-sweet air18 */\n', '#include <pthread.h>   /* ios-sweet air18 */\n#include <dlfcn.h>     /* ios-sweet air19 */\n')
    sub_once(rc, "extern \"C\" void\nrwm_render_begin(struct rwm_render_state *s, struct rwa_device *device)\n",
             r"""/* ios-sweet air19: the pipeline's label to the compiler library (sweet_air19_label, air_metal.c), once a pipeline */
extern "C" void
sweet_air19_bind(struct rwa_render *render, const char *label)
{
	static void (*name)(struct rwa_render *, const char *);
	static int looked;

	if (!looked) {
		const struct rwm_air *air = rwm_air();

		name = air->handle != nullptr ?
			       (void (*)(struct rwa_render *, const char *))dlsym(air->handle, "sweet_air19_label") : nullptr;
		looked = 1;
	}
	if (name != nullptr && render != nullptr && label != nullptr) {
		name(render, label);
	}
}

extern "C" void
rwm_render_begin(struct rwm_render_state *s, struct rwa_device *device)
""")
    sub_once(os.path.join(out, 'hakiosmetal.m'), "\tsweet_air14_census([[p label] UTF8String]);       /* ios-sweet air14 */\n",
             "\tsweet_air14_census([[p label] UTF8String]);       /* ios-sweet air14 */\n"
             "\tsweet_air19_bind([p render], [[p label] UTF8String]);   /* ios-sweet air19 */\n")
    print("patch-air plugin: air19 in (pipeline labels to the compiler library)")


def air35_plugin(out):
    """air35 (2026-12-19): no memoryless render targets, as metal2 since metal7. Every QuartzCore pass on air pairs its
    target with a second colour attachment of the same size (air18: "[1] fmt 80 720x1604 load 0 store 1"): QuartzCore's
    tile scratch, which it makes only where the device says it has memoryless targets. HakiOS's device has no answer of
    its own, so Apple's _MTLDevice answers from its table for feature profile 0 -- and every texture here is real memory
    (storage 0 whatever was asked), so on the Mali that scratch is a full-size image written back to RAM at the end of
    each pass (720x1604x4 = 4.6 MB a full-screen pass). On metal2 the same answer NO made QuartzCore drop the scratch
    from every pass and halved the GPU's fragment time (NOTES 2026-12-02, fetchult52: 13.8 -> 6.3 s in 79 s of replay).
    The switch is metal2's own: SweetMTLDriver sets SWEET_NO_MEMORYLESS for every process (/var/sweet/memoryless
    gives memoryless back, the abtest token "memless" too). "air35:" says the answer once a process, with Apple's."""
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, "- (BOOL)supportsSampleCount:(NSUInteger)count { return count == 1; }\n",
             """- (BOOL)supportsSampleCount:(NSUInteger)count { return count == 1; }

/* ios-sweet air35 (tools/air/patch-air.py): no memoryless render targets unless SweetMTLDriver's switch says so
 * (SWEET_NO_MEMORYLESS unset: /var/sweet/memoryless, or the abtest token "memless"); then Apple's own answer */
- (BOOL)supportsMemorylessRenderTargets
{
\tstatic int answer = -1;

\tif (answer < 0) {
\t\tstruct objc_super up = { self, class_getSuperclass([HakiosMetalDevice class]) };
\t\tint apple = -1;

\t\tif (class_getInstanceMethod(up.super_class, _cmd) != NULL) {
\t\t\tapple = ((BOOL (*)(struct objc_super *, SEL))objc_msgSendSuper)(&up, _cmd) ? 1 : 0;
\t\t}
\t\t/* Apple's base without an answer (-1): QuartzCore made its scratch until now, so it took memoryless as there */
\t\tanswer = getenv("SWEET_NO_MEMORYLESS") == NULL && apple != 0;
\t\trw_print("air35: supportsMemorylessRenderTargets asked, answering %d (Apple's table for this profile: %d; "
\t\t         "memoryless %s: /var/sweet/memoryless or the abtest token memless gives it back)\\n",
\t\t         answer, apple, getenv("SWEET_NO_MEMORYLESS") != NULL ? "off" : "on");
\t}
\treturn answer ? YES : NO;
}
""")
    print("patch-air plugin: air35 in (supportsMemorylessRenderTargets NO under SWEET_NO_MEMORYLESS)")


def air37_plugin(out):
    """air37 (2026-12-19): whether iOS 16's CoreAnimation draws into a mip level (or a slice) of a texture. The HakiOS
    pin we build (fa0e15f, 12 Nov) draws every pass into level 0 of slice 0 whatever the colour attachment names, and
    says nothing; HakiOS-MTK found on 16-17 Nov (274cb80, after our pin) that the iOS 27 window server blurs by drawing
    level after level of one texture (levels 1 to 6, each pass sampling the level above): drawn into level 0, every pass
    cleared what the next one read. If iOS 16 does the same for the icons' zoom (App Library -> home: icons, names and
    widgets grainy at about half resolution for ~1 s, the status bar sharp; ios-ui-issues), the levels below 0 are
    never drawn and level 0 is drawn over. Only says, changes nothing: "air37: pass #N into attachment I at level L
    slice S plane P of a WxH texture of N levels ..." for the first 24 such attachments, then every 1024th. (The blits
    that make the levels, generateMipmaps, are done by the GPU and already said by air13: "air13: mipmaps N asked".)"""
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, "\t\tair18_values[air18_n * 7 + 6] = i;\n\t\tair18_n++;\n",
             """\t\tair18_values[air18_n * 7 + 6] = i;
\t\tair18_n++;
\t\t/* ios-sweet air37: an attachment naming a level, slice or depth plane other than 0 (drawn into level 0 here) */
\t\tif ([attachment level] != 0 || [attachment slice] != 0 || [attachment depthPlane] != 0) {
\t\t\tstatic unsigned air37_seen;
\t\t\tunsigned n37 = __atomic_add_fetch(&air37_seen, 1, __ATOMIC_RELAXED);

\t\t\tif (n37 <= 24 || (n37 & 1023) == 0) {
\t\t\t\trw_print("air37: pass #%u into attachment %u at level %lu slice %lu plane %lu of a %lux%lu texture of %lu "
\t\t\t\t         "levels, format %lu, load %lu store %lu (drawn into level 0 of slice 0 here)\\n", n37, i,
\t\t\t\t         (unsigned long)[attachment level], (unsigned long)[attachment slice],
\t\t\t\t         (unsigned long)[attachment depthPlane], (unsigned long)[(id<MTLTexture>)texture width],
\t\t\t\t         (unsigned long)[(id<MTLTexture>)texture height],
\t\t\t\t         (unsigned long)[(id<MTLTexture>)texture mipmapLevelCount],
\t\t\t\t         (unsigned long)[(id<MTLTexture>)texture pixelFormat], (unsigned long)[attachment loadAction],
\t\t\t\t         (unsigned long)[attachment storeAction]);
\t\t\t}
\t\t}
""")
    print("patch-air plugin: air37 in (passes into a mip level or slice said)")


AIR38_DRAW_FIELD = (
    "\tunsigned sweet_clear_mask;\n\tfloat sweet_clear[8][4];\n};",
    "\tunsigned sweet_clear_mask;\n\tfloat sweet_clear[8][4];\n\n"
    "\t/* ios-sweet air38 (appended after air18's, in both copies): the mip level each colour attachment is drawn into\n"
    "\t * -- NULL, or one per attachment (MTLRenderPassColorAttachmentDescriptor.level); the pass is the size of the\n"
    "\t * smallest. HakiOS-MTK 274cb80 (17 Nov), after our pin. */\n"
    "\tconst unsigned *color_level;\n};")


def air38_mesa(tree):
    """air38 (2026-12-19), the library's half: a pass draws into the mip level its colour attachment names, HakiOS-MTK's
    274cb80 (17 Nov: the iOS 27 window server blurs by drawing level after level of one texture, each pass sampling the
    level above; drawn into level 0 every pass cleared what the next one read) brought to our pin fa0e15f, which draws
    into level 0 whatever is named. A render surface per level (kept with the texture, made at the first draw into
    it), the pass the size of that level (the smallest attachment's when they differ, Metal's render area). A pass
    into level 0 is drawn exactly as before; a pass that only clears still clears level 0 (as theirs). The plug-in
    gives the levels (air38_plugin); air.args "air_levels=0" gives none (level 0 for all, as before). air37 says
    whether iOS 16 draws into levels at all (for the icons grainy for ~1 s after the App Library)."""
    dst = os.path.join(tree, 'src', 'compiler', 'air')
    sub_once(os.path.join(dst, 'air_metal.h'), AIR38_DRAW_FIELD[0], AIR38_DRAW_FIELD[1])
    am = os.path.join(dst, 'air_metal.c')
    sub_once(am, "   struct pipe_surface *rt;\n",
             "   struct pipe_surface *rt;\n"
             "   /* ios-sweet air38: ... and one for each other mip level drawn into (rwa_draw.color_level), made at the first\n"
             "    * draw into it */\n"
             "   struct pipe_surface *sweet_rt_level[16];\n")
    sub_once(am, "   pipe_surface_reference(&texture->rt, NULL);\n",
             "   pipe_surface_reference(&texture->rt, NULL);\n"
             "   for (unsigned l = 0; l < ARRAY_SIZE(texture->sweet_rt_level); l++)   /* ios-sweet air38 */\n"
             "      pipe_surface_reference(&texture->sweet_rt_level[l], NULL);\n")
    sub_once(am, """      unsigned tw = t->shape.width;
      unsigned th = t->shape.height ? t->shape.height : 1;
      if (i == 0) {
         w = tw;
         h = th;
      } else if (tw != w || th != h) {""", """      /* ios-sweet air38: the mip level the attachment names, and that level's size */
      unsigned level = draw->color_level ? draw->color_level[i] : 0;
      if (level >= ARRAY_SIZE(t->sweet_rt_level) || level > t->res->last_level) {
         say(why, why_size, "colour attachment %u is drawn into mip level %u of a texture of %u", i, level,
             t->res->last_level + 1);
         return -1;
      }
      unsigned tw = u_minify(t->shape.width, level);
      unsigned th = u_minify(t->shape.height ? t->shape.height : 1, level);
      if (i == 0) {
         w = tw;
         h = th;
      } else if (draw->color_level && (tw != w || th != h)) {
         /* attachments of different levels: the pass is the size of the smallest (Metal's render area) */
         w = MIN2(w, tw);
         h = MIN2(h, th);
      } else if (tw != w || th != h) {""")
    sub_once(am, """      if (!t->rt)
         t->rt = pipe->create_surface(pipe, t->res,
            &(struct pipe_surface){ .format = t->res->format });
      surf[i] = t->rt;
""", """      unsigned level = draw->color_level ? draw->color_level[i] : 0;   /* ios-sweet air38 */
      if (level != 0) {
         if (!t->sweet_rt_level[level])
            t->sweet_rt_level[level] = pipe->create_surface(pipe, t->res,
               &(struct pipe_surface){ .format = t->res->format, .u.tex.level = level });
         surf[i] = t->sweet_rt_level[level];
      } else {
         if (!t->rt)
            t->rt = pipe->create_surface(pipe, t->res,
               &(struct pipe_surface){ .format = t->res->format });
         surf[i] = t->rt;
      }
""")
    print("patch-air mesa: air38 in (a pass draws into the mip level its colour attachment names)")


def air38_plugin(out):
    """air38, the plug-in's half (see air38_mesa): each colour attachment's level kept by the encoder
    (sweet_render_level, beside air18's sweet_render_action), carried in rwm_draw.color_level, and handed to the library
    as rwa_draw.color_level unless air.args says "air_levels=0" (said once a process: "air38: ...")."""
    sub_once(os.path.join(out, 'air_metal.h'), AIR38_DRAW_FIELD[0], AIR38_DRAW_FIELD[1])
    rh = os.path.join(out, 'metal', 'rwm.h')
    sub_once(rh, "\tstruct rwa_texture *color[8];\n\tunsigned color_count;\n",
             "\tstruct rwa_texture *color[8];\n"
             "\tunsigned color_level[8];        /* ios-sweet air38: the mip level of each (rwa_draw.color_level) */\n"
             "\tunsigned color_count;\n")
    sub_once(rh, "struct rwm_render_state {\n\tstruct rwa_device *device;\n",
             "struct rwm_render_state {\n\tstruct rwa_device *device;\n"
             "\tunsigned sweet_color_level[8];  /* ios-sweet air38: the mip level each colour attachment is drawn into */\n")
    sub_once(rh, "void sweet_air18_pass(const unsigned long *values, unsigned n);\n",
             "void sweet_air18_pass(const unsigned long *values, unsigned n);\n"
             "/* ios-sweet air38: colour attachment `index` is drawn into mip level `level` */\n"
             "void sweet_render_level(struct rwm_render_state *state, unsigned index, unsigned long level);\n")
    rc = os.path.join(out, 'metal', 'render.cpp')
    sub_once(rc, "\tfor (unsigned i = 0; i < s->color_count; i++) {\n\t\td->color[i] = mesa_of(s->color[i].core);\n\t}\n",
             "\tfor (unsigned i = 0; i < s->color_count; i++) {\n\t\td->color[i] = mesa_of(s->color[i].core);\n"
             "\t\td->color_level[i] = s->sweet_color_level[i];   /* ios-sweet air38 */\n\t}\n")
    sub_once(rc, "/* ios-sweet air18: the pass's colour attachments, once per kind */\n",
             """/* ios-sweet air38: the mip level a colour attachment names (0 for all with air.args "air_levels=0") */
extern "C" void
sweet_render_level(struct rwm_render_state *s, unsigned index, unsigned long level)
{
	static int on = -1;

	if (on < 0) {
		on = !rwm_boot_arg("air_levels=0");
		rwm_print("air38: a pass draws into the mip level its colour attachment names %s\\n",
			  on ? "on" : "off (air_levels=0: level 0 for all, as before)");
	}
	if (index < 8) {
		s->sweet_color_level[index] = on ? (unsigned)level : 0;
	}
}

/* ios-sweet air18: the pass's colour attachments, once per kind */
""")
    dr = os.path.join(out, 'metal', 'draw.cpp')
    sub_once(dr, "\tdraw.color = d->color;\n\tdraw.color_count = d->color_count;\n",
             "\tdraw.color = d->color;\n\tdraw.color_count = d->color_count;\n"
             "\t/* ios-sweet air38: the levels only when one is not 0, so a pass into level 0 is checked and drawn as before */\n"
             "\tfor (unsigned i = 0; i < d->color_count && i < 8; i++) {\n"
             "\t\tif (d->color_level[i] != 0) {\n\t\t\tdraw.color_level = d->color_level;\n\t\t\tbreak;\n\t\t}\n\t}\n")
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, "\t\tsweet_render_action(&_state, i, (unsigned long)[attachment loadAction],\n"
                 "\t\t\t\t    (const double[4]){ c.red, c.green, c.blue, c.alpha });\n",
             "\t\tsweet_render_action(&_state, i, (unsigned long)[attachment loadAction],\n"
             "\t\t\t\t    (const double[4]){ c.red, c.green, c.blue, c.alpha });\n"
             "\t\tsweet_render_level(&_state, i, (unsigned long)[attachment level]);   /* ios-sweet air38 */\n")
    print("patch-air plugin: air38 in (each colour attachment's mip level to the library)")


AIR42_FLAG = "#define SWEET_RES_MEMORYLESS (PIPE_RESOURCE_FLAG_FRONTEND_PRIV << 4)   /* ios-sweet air42 */\n"


def air42_mesa(tree):
    """air42 (2026-12-20), the library's half: what air35 saved (round 58: CoreAnimation's full-screen scratch
    attachment, written back to memory at the end of every pass, ~4.6 MB each), taken back without changing what
    CoreAnimation draws. air35 answered supportsMemorylessRenderTargets NO and CoreAnimation then left out everything
    drawn through its masks and backdrops (air40). Here the device still says nothing, CoreAnimation still asks for its
    scratch texture with MTLStorageModeMemoryless, and that texture's resource is flagged (sweet_air42_set_memoryless,
    called by the plug-in, air42_plugin): panfrost does not write a flagged colour target back at the end of a batch
    (fb->rts[i].discard, decided at submission in panfrost_batch_to_fb_info on the very batch, with the resolve bits
    of its other targets in hand) and forgets its contents (valid bit), so no later pass loads garbage back. Metal
    itself keeps nothing of a memoryless texture past its pass (Apple, "Choosing a resource storage mode for Apple
    GPUs"). HakiOS-MTK did the same at its pass switch (8804597) and turned it off again (c562659) after the Mali
    failed fragment chains (0x58/0x5b): at their pass switch the framebuffer bound is the empty one each draw ends
    with, so pipe->invalidate_resource took another batch (an empty one, or a clear-only pass left bound) and could
    leave one writing nothing back. Not repeated here: no invalidate at all, the decision is made on the batch itself,
    a batch keeps at least one target written (else none is discarded), and only 8-bit RGBA/BGRA single-sample
    targets are discarded (panfrost's discarded-target descriptor forces the tile format to R8G8B8A8 -- HakiOS's
    iOS 27 memoryless targets were RGBA16Float and R32Float). Off unless air.args "air_discard=1" or the abtest token
    "discard" (air_discard=0 wins); while off the flagged targets still written back are counted ("air42:" lines)."""
    am = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')
    sub_once(am, "void\nrwa_texture_destroy(struct rwa_texture *texture)\n{\n",
             AIR42_FLAG + r"""
/* ios-sweet air42: whether memoryless colour targets are left unwritten at the end of a pass (pan_job.c) --
 * air.args "air_discard=1" or the abtest token "discard" (SWEET_AB_PHASE), "air_discard=0" wins; said once a process */
__attribute__((visibility("default"))) int sweet_air42_on(void);
int
sweet_air42_on(void)
{
   extern void sweet_air_line(const char *text, size_t len);
   static int on = -1;

   if (on < 0) {
      char text[1024] = "", line[200];
      const char *phase = getenv("SWEET_AB_PHASE");
      FILE *f = fopen("/var/sweet/air.args", "r");
      int len;

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);

         text[n] = '\0';
         fclose(f);
      }
      on = strstr(text, "air_discard=1") != NULL || (phase != NULL && strstr(phase, "discard") != NULL);
      if (strstr(text, "air_discard=0") != NULL)
         on = 0;
      len = snprintf(line, sizeof(line), "air42: memoryless colour targets %s (phase %s)",
                     on ? "NOT written back at the end of a pass" : "written back as before", phase ? phase : "none");
      if (len > 0)
         sweet_air_line(line, MIN2((size_t)len, sizeof(line) - 1));
   }
   return on;
}

/* ios-sweet air42: the plug-in's word that this texture was asked MTLStorageModeMemoryless */
__attribute__((visibility("default"))) void sweet_air42_set_memoryless(struct rwa_texture *t);
void
sweet_air42_set_memoryless(struct rwa_texture *t)
{
   if (t != NULL && t->res != NULL)
      t->res->flags |= SWEET_RES_MEMORYLESS;
}

/* ios-sweet air42: whether the texture is to say MTLStorageModeMemoryless (asked so, and air42 on) */
__attribute__((visibility("default"))) int sweet_air42_is_memoryless(const struct rwa_texture *t);
int
sweet_air42_is_memoryless(const struct rwa_texture *t)
{
   return t != NULL && t->res != NULL && (t->res->flags & SWEET_RES_MEMORYLESS) != 0 && sweet_air42_on();
}

void
rwa_texture_destroy(struct rwa_texture *texture)
{
""")
    pj = os.path.join(tree, 'src', 'gallium', 'drivers', 'panfrost', 'pan_job.c')
    sub_once(pj, "#include <stdio.h>   /* ios-sweet air17 */\n",
             "#include <stdio.h>   /* ios-sweet air17 */\n#include <time.h>    /* ios-sweet air42 */\n"
             "#include \"util/bitscan.h\"   /* ios-sweet air42 */\n")
    sub_once(pj, "#define foreach_batch(ctx, idx)",
             AIR42_FLAG + r"""extern int sweet_air42_on(void);
static uint64_t sweet_air42_n[4];   /* batches with one left unwritten, targets left unwritten, batches that would have
                                     * written nothing (all kept), targets written back while off */
static time_t sweet_air42_told;

/* ios-sweet air42: the colour targets of this batch not to write back -- those whose texture was asked memoryless
 * (air_metal.c flags the resource), drawn into by the batch, 8-bit RGBA/BGRA (the format panfrost's discarded-target
 * descriptor forces), single sample, and only while another target of the batch is still written back */
static unsigned
sweet_air42_mask(const struct panfrost_batch *batch)
{
   unsigned ml = 0;
   bool any = false;

   for (unsigned i = 0; i < batch->key.nr_cbufs; i++) {
      const struct pipe_surface *surf = batch->key.cbufs[i];
      const unsigned bit = PIPE_CLEAR_COLOR0 << i;

      if (surf == NULL || surf->texture == NULL || !(surf->texture->flags & SWEET_RES_MEMORYLESS))
         continue;
      any = true;
      if (!(batch->resolve & bit))
         continue;
      if (surf->format != PIPE_FORMAT_B8G8R8A8_UNORM && surf->format != PIPE_FORMAT_B8G8R8X8_UNORM &&
          surf->format != PIPE_FORMAT_R8G8B8A8_UNORM && surf->format != PIPE_FORMAT_R8G8B8X8_UNORM)
         continue;
      if (MAX2(surf->nr_samples, surf->texture->nr_samples) > 1)
         continue;
      ml |= bit;
   }
   if (!any)
      return 0;
   if (!sweet_air42_on()) {
      sweet_air42_n[3] += util_bitcount(ml);
      ml = 0;
   } else if (ml != 0 && !(batch->resolve & ~ml & (PIPE_CLEAR_COLOR | PIPE_CLEAR_DEPTHSTENCIL))) {
      sweet_air42_n[2]++;
      ml = 0;
   } else if (ml != 0) {
      sweet_air42_n[0]++;
      sweet_air42_n[1] += util_bitcount(ml);
   }
   const time_t now = time(NULL);
   if (now >= sweet_air42_told + 10) {
      char line[220];
      int len;

      sweet_air42_told = now;
      len = snprintf(line, sizeof(line),
                     "air42: %llu batches left %llu memoryless targets unwritten, %llu kept (nothing else written), "
                     "%llu written back (off)",
                     (unsigned long long)sweet_air42_n[0], (unsigned long long)sweet_air42_n[1],
                     (unsigned long long)sweet_air42_n[2], (unsigned long long)sweet_air42_n[3]);
      if (len > 0)
         sweet_air_line(line, MIN2((size_t)len, sizeof(line) - 1));
   }
   return ml;
}

#define foreach_batch(ctx, idx)""")
    sub_once(pj, """   for (unsigned i = 0; i < fb->rt_count; i++) {
      struct pipe_surface *surf = batch->key.cbufs[i];
""", """   const unsigned sweet_ml = reserve ? 0 : sweet_air42_mask(batch);   /* ios-sweet air42 */

   for (unsigned i = 0; i < fb->rt_count; i++) {
      struct pipe_surface *surf = batch->key.cbufs[i];
""")
    sub_once(pj, "      fb->rts[i].discard = !reserve && !(batch->resolve & mask);\n",
             "      fb->rts[i].discard = !reserve && (!(batch->resolve & mask) || (sweet_ml & mask));   /* ios-sweet air42 */\n")
    sub_once(pj, """         memset(fb->rts[i].clear_value, 0, sizeof(fb->rts[i].clear_value));
      }
   }
""", """         memset(fb->rts[i].clear_value, 0, sizeof(fb->rts[i].clear_value));
      }
      /* ios-sweet air42: not written back, so what memory holds is not this pass's: no later pass loads it back */
      if (sweet_ml & mask)
         BITSET_CLEAR(prsrc->valid.data, fb->rts[i].view->first_level);
   }
""")
    print("patch-air mesa: air42 in (memoryless colour targets not written back, while air_discard=1 / token discard)")


def air42_plugin(out):
    """air42, the plug-in's half (see air42_mesa): a texture made from a descriptor asking MTLStorageModeMemoryless (3)
    is told to the library (sweet_air42_set_memoryless; "air42: texture WxH fmt F asked memoryless" for the first 8),
    and while air42 is on it says storage mode 3, as Metal would -- so CoreAnimation, which picks its store action and
    its texture reuse by what the texture says, does not take it for a texture that keeps its contents. Off: storage 0
    as before (only the flag, for the library's count)."""
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, """/* whether the lookup below may settle for a pipeline that differs by a blend mode: only once""",
             """/* ios-sweet air42: a texture asked MTLStorageModeMemoryless (CoreAnimation's scratch attachment of its passes) told
 * to the library, whose panfrost then leaves it unwritten at the end of a pass while air42 is on (air_discard=1 or
 * the abtest token "discard") -- Metal keeps nothing of a memoryless texture past its pass */
static void (*sweet_air42_set)(struct rwa_texture *);
static int (*sweet_air42_is)(const struct rwa_texture *);

static void
sweet_air42_look(void)
{
	static int looked;

	if (!looked) {
		sweet_air42_set = (void (*)(struct rwa_texture *))dlsym(rwm_air()->handle, "sweet_air42_set_memoryless");
		sweet_air42_is = (int (*)(const struct rwa_texture *))dlsym(rwm_air()->handle, "sweet_air42_is_memoryless");
		if (sweet_air42_set == NULL || sweet_air42_is == NULL)
			rw_print("air42: the library has no sweet_air42_set_memoryless / sweet_air42_is_memoryless\\n");
		looked = 1;
	}
}

static void
sweet_air42_memoryless(struct rwa_texture *texture, MTLTextureDescriptor *descriptor, unsigned format, unsigned w,
		       unsigned h)
{
	static unsigned told;

	if ((NSUInteger)[descriptor storageMode] != 3 /* MTLStorageModeMemoryless */)
		return;
	sweet_air42_look();
	if (sweet_air42_set != NULL)
		sweet_air42_set(texture);
	if (told++ < 8)
		rw_print("air42: texture %ux%u fmt %u asked memoryless, %lu sample(s)\\n", w, h, format,
			 (unsigned long)[descriptor sampleCount]);
}

/* ios-sweet air42: storage mode 3 for a texture asked memoryless while air42 is on */
static int
sweet_air42_says_memoryless(const struct rwa_texture *texture)
{
	sweet_air42_look();
	return sweet_air42_is != NULL && texture != NULL && sweet_air42_is(texture);
}

/* whether the lookup below may settle for a pipeline that differs by a blend mode: only once""")
    sub_once(hm, '\tsweet_air22_swizzle(texture, descriptor, shape.pixel_format, shape.width, shape.height, "descriptor");\n',
             '\tsweet_air22_swizzle(texture, descriptor, shape.pixel_format, shape.width, shape.height, "descriptor");\n'
             '\tsweet_air42_memoryless(texture, descriptor, shape.pixel_format, shape.width, shape.height);   /* ios-sweet air42 */\n')
    sub_once(hm, """- (NSUInteger)storageMode
{
	return rwm_texture_shape(_core)->sample_count > 1 ? 2 : 0;   /* MTLStorageModePrivate : Shared */
}""", """- (NSUInteger)storageMode
{
	if (sweet_air42_says_memoryless(rwm_texture_mesa(_core)))   /* ios-sweet air42 */
		return 3;   /* MTLStorageModeMemoryless */
	return rwm_texture_shape(_core)->sample_count > 1 ? 2 : 0;   /* MTLStorageModePrivate : Shared */
}""")
    print("patch-air plugin: air42 in (textures asked memoryless told to the library)")


def air44_mesa(tree):
    """air44 (2026-12-20), the GPU in the openings: CoreAnimation's frame kept in AFBC memory of the GPU's own.
    Round 70's chain sample: the heavy frames re-enter the window server's 750x1670 frame ~5 times (a blur reads what
    was drawn so far, then drawing goes on), and each pass into it loads the whole frame into the tiles and writes it
    all back, LINEAR (chain tag "rtLpw"): ~5 MB read + ~5 MB written, ~1.5 ms a pass. At 375 pt the frame's own memory
    is read by nobody but the GPU: SweetMTLDriver's airhook scales it into a panel-sized shadow (720x1604) on the GPU
    and the kernel copies the shadow (0156: once a surface has a shadow, its swaps always use the shadow). So once a
    surface is seen sampled by that shadow pass (one panel-sized target, a presented-size texture), its texture's
    resource is moved into AFBC (16x16, sparse, tiled headers with solid-colour blocks where panfrost picks them, as
    CoreAnimation's own scratch "Acw" already is): pan_resource_modifier_convert (Mesa, "panfrost: add resource
    modifier conversion", Jan 2021) copies what it holds and swaps the BO; samplers and render surfaces follow the
    resource (panfrost_update_sampler_view checks the BO and the modifier). AFBC is lossless and up to ~50 % less
    bandwidth (Arm; their Vulkan sample measured -33 % write bandwidth), more on flat UI blocks. Every other texture
    over the same surface, made before or after, is pointed at the same moved resource (else it would read the old
    memory). Only for big BGRA8 surfaces sampled by the panel's shadow pass, so nothing another process reads (poster
    snapshots, widgets) moves. Off unless air.args "air_fbafbc=1" or the abtest token "fbafbc" ("air_fbafbc=0" wins),
    and only when the frame is presented scaled (kernel sysctl sweetmali.fbshadow: panel != presented)."""
    pr = os.path.join(tree, 'src', 'gallium', 'drivers', 'panfrost', 'pan_resource.c')
    sub_once(pr, "/* Validate that an AFBC/AFRC resource may be used as a particular format. If it\n",
             r"""/* ios-sweet air44: an imported (IOSurface, linear) colour image moved into AFBC memory of the GPU's own, what it
 * holds copied over (pan_resource_modifier_convert's blit, which flushes its writer first). 1, or 0 with the reason. */
#include <stdio.h>
int sweet_air44_make_private(struct pipe_context *pctx, struct pipe_resource *prsrc, char *why, size_t why_size);
int
sweet_air44_make_private(struct pipe_context *pctx, struct pipe_resource *prsrc, char *why, size_t why_size)
{
   struct panfrost_context *ctx = pan_context(pctx);
   struct panfrost_device *dev = pan_device(pctx->screen);
   struct panfrost_resource *rsrc = pan_resource(prsrc);

   if (rsrc->image.layout.modifier != DRM_FORMAT_MOD_LINEAR) {
      snprintf(why, why_size, "not linear (modifier %#llx)", (unsigned long long)rsrc->image.layout.modifier);
      return 0;
   }
   if (prsrc->target != PIPE_TEXTURE_2D || prsrc->last_level != 0 || prsrc->array_size != 1 ||
       prsrc->nr_samples > 1 || prsrc->next != NULL) {
      snprintf(why, why_size, "not one plain 2D image");
      return 0;
   }
   if (!dev->has_afbc || !panfrost_format_supports_afbc(dev->arch, prsrc->format)) {
      snprintf(why, why_size, "no AFBC for %s here", util_format_name(prsrc->format));
      return 0;
   }
   uint64_t afbc = AFBC_FORMAT_MOD_BLOCK_SIZE_16x16 | AFBC_FORMAT_MOD_SPARSE;
   if (panfrost_afbc_can_ytr(prsrc->format))
      afbc |= AFBC_FORMAT_MOD_YTR;
   if (panfrost_should_tile_afbc(dev, rsrc))
      afbc |= AFBC_FORMAT_MOD_TILED | AFBC_FORMAT_MOD_SC;
   const uint64_t mod = DRM_FORMAT_MOD_ARM_AFBC(afbc);

   /* the import's modifier is fixed (panfrost_resource_from_handle); from here on the memory is the GPU's own */
   rsrc->modifier_constant = false;
   pan_resource_modifier_convert(ctx, rsrc, mod, true, "ios-sweet air44: the window server's frame in AFBC");
   if (rsrc->image.layout.modifier != mod) {
      rsrc->modifier_constant = true;
      snprintf(why, why_size, "the conversion left modifier %#llx", (unsigned long long)rsrc->image.layout.modifier);
      return 0;
   }
   snprintf(why, why_size, "AFBC modifier %#llx%s%s, %u KB", (unsigned long long)mod,
            (afbc & AFBC_FORMAT_MOD_TILED) ? ", tiled headers" : "", (afbc & AFBC_FORMAT_MOD_YTR) ? ", YTR" : "",
            (unsigned)(panfrost_bo_size(rsrc->bo) >> 10));
   return 1;
}

/* Validate that an AFBC/AFRC resource may be used as a particular format. If it
""")
    am = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')
    sub_once(am, """   unsigned char sweet_swizzle[4];
   bool sweet_swizzled;
};
""", """   unsigned char sweet_swizzle[4];
   bool sweet_swizzled;

   /* ios-sweet air44: the IOSurface it was made over (0: none), and its frame's move into AFBC: 0 not asked, 1 to move
    * at its next draw, 2 moved (or sharing the moved resource), -1 refused */
   uint32_t sweet_air44_id;
   int sweet_air44_state;
};
""")
    sub_once(am, """struct rwa_texture *
rwa_texture_create(struct rwa_device *device, const struct rwa_texture_shape *shape,
                   char *why, size_t why_size)
{
""", r"""/* ---- ios-sweet air44: the window server's frame in AFBC (tools/air/patch-air.py air44_mesa) ---- */
typedef struct __IOSurface *SweetAir44SurfaceRef;
extern SweetAir44SurfaceRef IOSurfaceLookup(uint32_t csid);
extern void *IOSurfaceGetBaseAddress(SweetAir44SurfaceRef buffer);
extern size_t IOSurfaceGetAllocSize(SweetAir44SurfaceRef buffer);
extern void CFRelease(const void *cf);
extern void sweet_air_line(const char *text, size_t len);
extern int sweet_air44_make_private(struct pipe_context *pctx, struct pipe_resource *prsrc, char *why, size_t why_size);

#define SWEET_AIR44_KEPT 8
#define SWEET_AIR44_LIVE 64
/* the moved frames, by surface (number, base address and size: a number can come back for another surface); each holds
 * a reference, so a texture made later over the same surface gets the moved resource and not the old memory */
static struct {
   uint32_t id;
   uintptr_t base;
   size_t size;
   struct pipe_resource *res;
} sweet_air44_kept[SWEET_AIR44_KEPT];
static struct rwa_texture *sweet_air44_live[SWEET_AIR44_LIVE];   /* textures over big BGRA8 surfaces, alive */
static pthread_mutex_t sweet_air44_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned sweet_air44_moved, sweet_air44_shared, sweet_air44_told;

static void
sweet_air44_say(const char *fmt, ...)
{
   char line[300];
   va_list ap;

   va_start(ap, fmt);
   int len = vsnprintf(line, sizeof(line), fmt, ap);
   va_end(ap);
   if (len > 0)
      sweet_air_line(line, MIN2((size_t)len, sizeof(line) - 1));
}

/* air.args "air_fbafbc=1" or the abtest token "fbafbc" (SWEET_AB_PHASE); "air_fbafbc=0" wins; said once a process */
__attribute__((visibility("default"))) int sweet_air44_on(void);
int
sweet_air44_on(void)
{
   static int on = -1;

   if (on < 0) {
      char text[1024] = "";
      const char *phase = getenv("SWEET_AB_PHASE");
      FILE *f = fopen("/var/sweet/air.args", "r");
      int v;

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);

         text[n] = '\0';
         fclose(f);
      }
      v = strstr(text, "air_fbafbc=1") != NULL || (phase != NULL && strstr(phase, "fbafbc") != NULL);
      if (strstr(text, "air_fbafbc=0") != NULL)
         v = 0;
      sweet_air44_say("air44: the window server's frame %s (phase %s)",
                      v ? "moved into AFBC once the panel's shadow samples it" : "in its surface's memory, as before",
                      phase ? phase : "none");
      on = v;
   }
   return on;
}

/* the moved frames so far (the plug-in's shots of the panel's shadow start with the first) */
__attribute__((visibility("default"))) unsigned sweet_air44_count(void);
unsigned
sweet_air44_count(void)
{
   return sweet_air44_moved;
}

/* whether surface `id` is a moved frame: its memory is not drawn any more (the plug-in does not clean it after the GPU) */
__attribute__((visibility("default"))) int sweet_air44_private_surface(uint32_t id);
int
sweet_air44_private_surface(uint32_t id)
{
   int found = 0;

   if (id == 0 || sweet_air44_moved == 0)
      return 0;
   pthread_mutex_lock(&sweet_air44_lock);
   for (unsigned i = 0; i < SWEET_AIR44_KEPT; i++)
      found |= sweet_air44_kept[i].id == id;
   pthread_mutex_unlock(&sweet_air44_lock);
   return found;
}

static bool
sweet_air44_where(uint32_t id, uintptr_t *base, size_t *size)
{
   SweetAir44SurfaceRef s = IOSurfaceLookup(id);

   if (s == NULL)
      return false;
   *base = (uintptr_t)IOSurfaceGetBaseAddress(s);
   *size = IOSurfaceGetAllocSize(s);
   CFRelease(s);
   return true;
}

static bool
sweet_air44_big_bgra(const struct pipe_resource *res)
{
   return res != NULL && (res->format == PIPE_FORMAT_B8G8R8A8_UNORM || res->format == PIPE_FORMAT_B8G8R8A8_SRGB) &&
          res->target == PIPE_TEXTURE_2D && res->width0 >= 256 && res->height0 >= 256;
}

/* a texture just made over surface `id` (rwa_texture_from_surface, any thread): remembered when big BGRA8, and given the
 * moved resource when that surface's frame was moved already (same size and format) */
static void
sweet_air44_imported(struct rwa_texture *t, int id)
{
   if (t == NULL || id <= 0)
      return;
   t->sweet_air44_id = (uint32_t)id;
   if (!sweet_air44_big_bgra(t->res) || !sweet_air44_on())
      return;
   pthread_mutex_lock(&sweet_air44_lock);
   for (unsigned i = 0; i < SWEET_AIR44_KEPT; i++) {
      uintptr_t base = 0;
      size_t size = 0;

      if (sweet_air44_kept[i].id == 0)
         continue;
      if (!sweet_air44_where(sweet_air44_kept[i].id, &base, &size) || base != sweet_air44_kept[i].base ||
          size != sweet_air44_kept[i].size) {
         /* that surface is gone (or its number is another's now): its moved frame goes too */
         pipe_resource_reference(&sweet_air44_kept[i].res, NULL);
         sweet_air44_kept[i].id = 0;
         continue;
      }
      if (sweet_air44_kept[i].id != (uint32_t)id)
         continue;
      if (sweet_air44_kept[i].res->format == t->res->format && sweet_air44_kept[i].res->width0 == t->res->width0 &&
          sweet_air44_kept[i].res->height0 == t->res->height0) {
         pipe_resource_reference(&t->res, sweet_air44_kept[i].res);
         t->sweet_air44_state = 2;
         if (sweet_air44_shared++ < 8)
            sweet_air44_say("air44: a new texture over surface %d gets its moved frame", id);
      } else if (sweet_air44_told++ < 8) {
         sweet_air44_say("air44: surface %d asked again as %s %ux%u, unlike its moved frame: over its old memory", id,
                         util_format_name(t->res->format), t->res->width0, t->res->height0);
      }
   }
   for (unsigned i = 0; i < SWEET_AIR44_LIVE; i++) {
      if (sweet_air44_live[i] == NULL) {
         sweet_air44_live[i] = t;
         break;
      }
   }
   pthread_mutex_unlock(&sweet_air44_lock);
}

/* rwa_texture_destroy: out of the list */
static void
sweet_air44_forget(struct rwa_texture *t)
{
   if (t->sweet_air44_id == 0 || !sweet_air44_big_bgra(t->res))
      return;
   pthread_mutex_lock(&sweet_air44_lock);
   for (unsigned i = 0; i < SWEET_AIR44_LIVE; i++) {
      if (sweet_air44_live[i] == t)
         sweet_air44_live[i] = NULL;
   }
   pthread_mutex_unlock(&sweet_air44_lock);
}

/* at a draw into `t`, asked to move (state 1): its frame into AFBC, and every other texture over its surface with it */
static void
sweet_air44_move(struct pipe_context *pipe, struct rwa_texture *t)
{
   char why[200] = "";
   uintptr_t base = 0;
   size_t size = 0;
   const uint64_t t0 = os_time_get_nano();

   t->sweet_air44_state = -1;
   if (!sweet_air44_where(t->sweet_air44_id, &base, &size)) {
      sweet_air44_say("air44: surface %u is gone: its texture stays as it was", t->sweet_air44_id);
      return;
   }
   /* every pass so far sent off, those into other textures over this surface as well */
   pipe->flush(pipe, NULL, 0);
   if (!sweet_air44_make_private(pipe, t->res, why, sizeof(why))) {
      sweet_air44_say("air44: surface %u (%ux%u) stays in its own memory: %s", t->sweet_air44_id, t->res->width0,
                      t->res->height0, why);
      return;
   }
   t->sweet_air44_state = 2;

   unsigned others = 0, slot = 0;

   pthread_mutex_lock(&sweet_air44_lock);
   for (unsigned i = 0; i < SWEET_AIR44_LIVE; i++) {
      struct rwa_texture *o = sweet_air44_live[i];

      if (o == NULL || o == t || o->sweet_air44_id != t->sweet_air44_id || o->res == t->res || o->res == NULL ||
          o->res->format != t->res->format || o->res->width0 != t->res->width0 || o->res->height0 != t->res->height0)
         continue;
      pipe_sampler_view_reference(&o->view, NULL);
      pipe_surface_reference(&o->rt, NULL);
      for (unsigned l = 0; l < ARRAY_SIZE(o->sweet_rt_level); l++)
         pipe_surface_reference(&o->sweet_rt_level[l], NULL);
      pipe_resource_reference(&o->res, t->res);
      o->sweet_air44_state = 2;
      others++;
   }
   for (unsigned i = 0; i < SWEET_AIR44_KEPT; i++) {
      if (sweet_air44_kept[i].id == 0 || sweet_air44_kept[i].id == t->sweet_air44_id) {
         slot = i;
         break;
      }
      slot = (sweet_air44_moved + 1) % SWEET_AIR44_KEPT;
   }
   pipe_resource_reference(&sweet_air44_kept[slot].res, t->res);
   sweet_air44_kept[slot].id = t->sweet_air44_id;
   sweet_air44_kept[slot].base = base;
   sweet_air44_kept[slot].size = size;
   sweet_air44_moved++;
   pthread_mutex_unlock(&sweet_air44_lock);
   sweet_air44_say("air44: surface %u (%ux%u %s) now drawn in memory of the GPU's own: %s; %.1f ms with the copy, %u other "
                   "textures over it moved with it", t->sweet_air44_id, t->res->width0, t->res->height0,
                   util_format_name(t->res->format), why, (os_time_get_nano() - t0) / 1e6, others);
}

/* rwa_render_draw, before its framebuffer: the shadow pass names the frames to move; a draw into one moves it */
static void
sweet_air44_draw(struct pipe_context *pipe, const struct rwa_draw *draw)
{
   static int on = -1;
   static uint32_t dims[4];   /* panel w, h, presented w, h */

   if (on < 0) {
      uint32_t v[8];
      size_t n = sizeof(v);

      on = sweet_air44_on();
      if (on && (sysctlbyname("sweetmali.fbshadow", v, &n, NULL, 0) != 0 || n < sizeof(v) || v[0] == 0 || v[2] == 0 ||
                 (v[0] == v[2] && v[1] == v[3]))) {
         sweet_air44_say("air44: off, the frame is not presented scaled (panel %ux%u, presented %ux%u)",
                         n >= sizeof(v) ? v[0] : 0, n >= sizeof(v) ? v[1] : 0, n >= sizeof(v) ? v[2] : 0,
                         n >= sizeof(v) ? v[3] : 0);
         on = 0;
      }
      if (on)
         memcpy(dims, v, sizeof(dims));
   }
   if (!on)
      return;
   /* SweetMTLDriver's airhook: one panel-sized target, the presented-size frame sampled */
   if (draw->color_count == 1 && draw->color[0] != NULL && draw->color[0]->res != NULL &&
       draw->color[0]->res->width0 == dims[0] && draw->color[0]->res->height0 == dims[1]) {
      for (unsigned i = 0; i < draw->fragment.texture_count; i++) {
         struct rwa_texture *t = draw->fragment.textures[i];

         if (t != NULL && t->sweet_air44_state == 0 && t->sweet_air44_id != 0 && sweet_air44_big_bgra(t->res) &&
             t->res->width0 == dims[2] && t->res->height0 == dims[3]) {
            t->sweet_air44_state = 1;
            sweet_air44_say("air44: surface %u (%ux%u) is drawn into the panel's shadow: moved at its next draw",
                            t->sweet_air44_id, t->res->width0, t->res->height0);
         }
      }
      return;
   }
   for (unsigned i = 0; i < draw->color_count; i++) {
      struct rwa_texture *t = draw->color[i];

      if (t != NULL && t->sweet_air44_state == 1)
         sweet_air44_move(pipe, t);
   }
}

struct rwa_texture *
rwa_texture_create(struct rwa_device *device, const struct rwa_texture_shape *shape,
                   char *why, size_t why_size)
{
""")
    sub_once(am, """   const struct rwa_surface_import import = {
      .id = surface_id, .offset = offset, .row_bytes = row_bytes };

   return texture_of_shape(device, shape, &import, why, why_size);
}
""", """   const struct rwa_surface_import import = {
      .id = surface_id, .offset = offset, .row_bytes = row_bytes };

   struct rwa_texture *sweet_t = texture_of_shape(device, shape, &import, why, why_size);

   sweet_air44_imported(sweet_t, surface_id);   /* ios-sweet air44 */
   return sweet_t;
}
""")
    sub_once(am, """   if (!texture)
      return;
   argbuf_scrub(texture->device, NULL, texture, NULL);
""", """   if (!texture)
      return;
   sweet_air44_forget(texture);   /* ios-sweet air44 */
   argbuf_scrub(texture->device, NULL, texture, NULL);
""")
    sub_once(am, """   struct pipe_surface *surf[PIPE_MAX_COLOR_BUFS] = { 0 };
   struct pipe_surface *zsurf = NULL;
""", """   sweet_air44_draw(pipe, draw);   /* ios-sweet air44: before the framebuffer is made of its textures */
   struct pipe_surface *surf[PIPE_MAX_COLOR_BUFS] = { 0 };
   struct pipe_surface *zsurf = NULL;
""")
    print("patch-air mesa: air44 in (the window server's frame moved into AFBC, while air_fbafbc=1 / token fbafbc)")


def air45_mesa(tree):
    """air45 (2026-12-20): what each fragment shader costs the Mali, as Mesa's own shader-db counts it. Round 73 and
    Luca's Reduce Transparency test: the openings' late frames are the frames with CoreAnimation's blurs (13+ passes,
    ~14 ms of GPU, 95 % of it fragment work), and four changes to memory and the CPU did not move them. Before changing
    the shaders' code, their cost by unit: bifrost_compile.c's bi_print_stats (the BIFROST_MESA_DEBUG=shaderdb line:
    arithmetic, texture, varying and load/store cycles, registers, threads) kept for each variant compiled, and one
    "air45:" line per fragment variant from pan_shader.c with the shader's function name (air_to_nir.c names the NIR
    after the Metal function: narrow_blur_23_frag_lph, fixed_frag_lph_cph...). Only at compiles: the first process of a
    new build compiles everything (air32/air34's records of another build are removed), so phase 1 says them all.
    Bounded: 700 lines a process."""
    bc = os.path.join(tree, 'src/panfrost/compiler/bifrost_compile.c')
    sub_once(bc, '#include "compiler.h"\n', """#include "compiler.h"
#include <stdio.h>   /* ios-sweet air45 */

#ifdef SWEET_IOS
/* ios-sweet air45: the statistics of the variant compiled last on this thread (pan_shader.c logs them) */
__attribute__((visibility("default"))) __thread char sweet_air45_stats[360];
#endif
""")
    sub_once(bc, """   if (!skip_internal &&
       ((bifrost_debug & BIFROST_DBG_SHADERDB) || inputs->debug)) {
""", """#ifdef SWEET_IOS
   if (!skip_internal) {   /* ios-sweet air45: the shader-db line, always, for pan_shader.c */
      char *st = ctx->arch >= 9 ? va_print_stats(ctx, binary->size - offset)
                                : bi_print_stats(ctx, binary->size - offset);
      snprintf(sweet_air45_stats, sizeof(sweet_air45_stats), "%s", st ? st : "");
      ralloc_free(st);
   }
#endif
   if (!skip_internal &&
       ((bifrost_debug & BIFROST_DBG_SHADERDB) || inputs->debug)) {
""")
    sh = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_shader.c')
    sub_once(sh, "   {  /* ios-sweet air16: a fragment shader that reads its targets, as compiled */\n",
             """   {  /* ios-sweet air45: each fragment variant's cost by unit, with the Metal function's name */
      extern __thread char sweet_air45_stats[360];
      extern void sweet_air_line(const char *text, size_t len);
      static unsigned said45;

      if (s->info.stage == MESA_SHADER_FRAGMENT && sweet_air45_stats[0] && said45 < 700) {
         const uint8_t *p = (const uint8_t *)out->binary.data;
         uint32_t h = 2166136261u;
         char line[520];

         for (unsigned i = 0; p != NULL && i < out->binary.size; i++)
            h = (h ^ p[i]) * 16777619u;
         said45++;
         int n = snprintf(line, sizeof(line), "air45: %s (bin %08x, %u bytes, %u registers): %s",
                          s->info.name ? s->info.name : "?", h, (unsigned)out->binary.size,
                          (unsigned)out->info.work_reg_count, sweet_air45_stats);
         if (n > 0)
            sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      }
      sweet_air45_stats[0] = '\\0';
   }
   {  /* ios-sweet air16: a fragment shader that reads its targets, as compiled */
""")
    print("patch-air mesa: air45 in (each fragment variant's shader-db statistics, 'air45:' lines)")


def air46_mesa(tree):
    """air46 (2026-12-20): a fragment shader's interpolated `half` inputs read as Mesa reads a GLSL mediump varying
    (why and what Mesa then does: tools/air/sweet_air_cache.c sweet_air46_on). air_to_nir.c translate_input: the
    variable keeps its 32-bit type (make_io_var widens it, and the read narrows it back as before) and is marked
    GLSL_PRECISION_MEDIUM; nir_lower_io carries that as io_semantics.medium_precision, and Panfrost's own passes do the
    rest. Flat inputs are left alone (Bifrost has no 16-bit flat varying). The translation records (air32) carry the
    switch in their key. Off unless air.args "air_fp16vary=1" or the abtest token "fp16vary"."""
    tx = os.path.join(tree, 'src', 'compiler', 'air', 'air_to_nir.c')
    sub_once(tx, """      if (c->nir->info.stage == MESA_SHADER_FRAGMENT)
         add_varying(c, name, slot, air_nir_components(t), node);
""", """      if (c->nir->info.stage == MESA_SHADER_FRAGMENT)
         add_varying(c, name, slot, air_nir_components(t), node);
#ifdef SWEET_IOS
      if (c->nir->info.stage == MESA_SHADER_FRAGMENT && air_nir_bit_size(c, t) == 16 &&
          air_type_is_float(air_type_scalar(t)) && var->data.interpolation != INTERP_MODE_FLAT) {
         /* ios-sweet air46: read at 16 bits and kept as F16 between the stages, as a GLSL mediump varying */
         extern int sweet_air46_on(void);
         extern void sweet_air_line(const char *text, size_t len);
         static unsigned said46;

         if (sweet_air46_on()) {
            var->data.precision = GLSL_PRECISION_MEDIUM;
            if (said46++ < 8) {
               char line[200];
               int n = snprintf(line, sizeof(line), "air46: %s reads %s (half%u, interpolated) as mediump",
                                c->nir->info.name ? c->nir->info.name : "?", name ? name : "?",
                                air_nir_components(t));
               if (n > 0)
                  sweet_air_line(line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line) - 1));
            }
         }
      }
#endif
""")
    print("patch-air mesa: air46 in (interpolated half inputs as mediump, while air_fp16vary=1 / token fp16vary)")


def air47_mesa(tree):
    """air47 (2026-12-20): the layer shader's code, to see where its arithmetic goes. Round 74 (air26 + air45): ~46 % of
    a heavy frame's GPU time is the main 750x1670 pass, ~36 draws, nearly all through QuartzCore's one layer shader
    fixed_frag_lph_cph (117 variants by function constants), arithmetic-bound (median 0.92 normalised cycles, up to 5.6);
    each full-screen layer ~1.1 ms. Two things, both read by hand afterwards:
    - pan_shader.c panfrost_shader_get: every fragment variant's binary hashed (FNV-1a, the same hash as air45's
      "bin"), for disk-cache hits too, kept with the GPU address it was uploaded to (stable: Mesa's variant array can
      move, the upload does not); pan_cmdstream.c (beside air19): "air47: LABEL uses bin H" once per pipeline label and
      variant (600 a process), so a costly pipeline's label leads to its code;
    - while the abtest token "shaderdump" or air.args air_shaderdump=1: each fragment variant compiled is written to
      /var/tmp/sweetair-dump-PID-N.txt (N 0-3, ~950 KB each: the fetch outbox keeps a file's last 1 MB): its bin, the
      air45 line, the NIR as Bifrost's backend left it and Bifrost's disassembly. Compiles happen in the first process
      of a new build (air34 cache), so the token goes on phase 1."""
    sh = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_shader.c')
    sub_once(sh, "   screen->vtbl.compile_shader(s, &inputs, &out->binary, &out->info);\n",
             r"""   screen->vtbl.compile_shader(s, &inputs, &out->binary, &out->info);
   if (s->info.stage == MESA_SHADER_FRAGMENT && sweet_air47_dump_on()) {   /* ios-sweet air47 */
      extern __thread char sweet_air45_stats[360];
      static simple_mtx_t lock47 = SIMPLE_MTX_INITIALIZER;
      static FILE *f;
      static unsigned file_no;
      static int done;

      simple_mtx_lock(&lock47);
      if (!done && f == NULL) {
         char path[80];
         snprintf(path, sizeof(path), "/var/tmp/sweetair-dump-%d-%u.txt", (int)getpid(), file_no);
         f = fopen(path, "w");
         if (f == NULL)
            done = 1;
      }
      if (f != NULL) {
         fprintf(f, "\n##### bin %08x %s, %u bytes, %u registers\n# %s\n", sweet_air47_hash(&out->binary),
                 s->info.name ? s->info.name : "?", (unsigned)out->binary.size, (unsigned)out->info.work_reg_count,
                 sweet_air45_stats);
         nir_print_shader(s, f);
         fprintf(f, "# disassembly\n");
         disassemble_bifrost(f, out->binary.data, out->binary.size, false);
         fflush(f);
         if (ftell(f) > 950 * 1024) {
            fclose(f);
            f = NULL;
            if (++file_no >= 4)
               done = 1;
         }
      }
      simple_mtx_unlock(&lock47);
   }
""")
    sub_once(sh, '#include <stdio.h>   /* ios-sweet air16 */\n', r"""#include <stdio.h>   /* ios-sweet air16 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ios-sweet air47: Bifrost's disassembler (src/panfrost/compiler/bifrost/disassemble.h, linked in libpanfrost_bifrost) */
void disassemble_bifrost(FILE *fp, const void *code, size_t size, bool verbose);

/* ios-sweet air47: a fragment variant's binary, hashed as air45's "bin" */
static uint32_t
sweet_air47_hash(const struct util_dynarray *bin)
{
   const uint8_t *p = (const uint8_t *)bin->data;
   uint32_t h = 2166136261u;

   for (unsigned i = 0; p != NULL && i < bin->size; i++)
      h = (h ^ p[i]) * 16777619u;
   return h;
}

/* ios-sweet air47: each fragment variant's upload address and bin, for pan_cmdstream.c's "air47: LABEL uses bin" */
#define SWEET_AIR47_MAX 2048
uint64_t sweet_air47_gpu[SWEET_AIR47_MAX];
uint32_t sweet_air47_bin[SWEET_AIR47_MAX];
unsigned sweet_air47_count;

static int
sweet_air47_dump_on(void)
{
   static int on = -1;

   if (on < 0) {
      const char *phase = getenv("SWEET_AB_PHASE");
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);
         text[n] = '\0';
         fclose(f);
      }
      on = strstr(text, "air_shaderdump=1") != NULL || (phase != NULL && strstr(phase, "shaderdump") != NULL);
   }
   return on;
}
""")
    sub_once(sh, """   util_dynarray_fini(&res.binary);
""", """   if (uncompiled->nir->info.stage == MESA_SHADER_FRAGMENT && res.binary.size) {   /* ios-sweet air47 */
      unsigned i = __atomic_fetch_add(&sweet_air47_count, 1, __ATOMIC_RELAXED);
      if (i < SWEET_AIR47_MAX) {
         sweet_air47_bin[i] = sweet_air47_hash(&res.binary);
         __atomic_store_n(&sweet_air47_gpu[i], state->bin.gpu, __ATOMIC_RELEASE);
      }
   }
   util_dynarray_fini(&res.binary);
""")
    cs = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_cmdstream.c')
    sub_once(cs, "         {  /* ios-sweet air19: each pipeline (CoreAnimation's label) once per combination */\n",
             r"""         {  /* ios-sweet air47: which fragment variant (air45's bin) each pipeline draws with */
            extern const char *sweet_air19_current_label;
            extern void sweet_air_line(const char *text, size_t len);
            extern uint64_t sweet_air47_gpu[];
            extern uint32_t sweet_air47_bin[];
            extern unsigned sweet_air47_count;
            static struct { uint32_t label; uint64_t gpu; } seen47[600];
            static unsigned nseen47;
            const char *label47 = sweet_air19_current_label ? sweet_air19_current_label : "(unnamed)";
            const uint64_t gpu47 = fs->bin.gpu;
            uint32_t lh = 2166136261u;
            bool fresh = nseen47 < 600 && gpu47 != 0;

            for (const char *c = label47; *c; c++)
               lh = (lh ^ (uint8_t)*c) * 16777619u;
            for (unsigned k = 0; fresh && k < nseen47; k++)
               fresh = !(seen47[k].label == lh && seen47[k].gpu == gpu47);
            if (fresh) {
               unsigned n47 = MIN2(__atomic_load_n(&sweet_air47_count, __ATOMIC_ACQUIRE), 2048u);
               uint32_t bin = 0;
               char line[200];

               seen47[nseen47].label = lh;
               seen47[nseen47++].gpu = gpu47;
               for (unsigned k = n47; k-- > 0;)
                  if (__atomic_load_n(&sweet_air47_gpu[k], __ATOMIC_ACQUIRE) == gpu47) {
                     bin = sweet_air47_bin[k];
                     break;
                  }
               int n = snprintf(line, sizeof(line), "air47: %s uses bin %08x", label47, bin);
               if (n > 0)
                  sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
            }
         }
         {  /* ios-sweet air19: each pipeline (CoreAnimation's label) once per combination */
""")
    print("patch-air mesa: air47 in ('air47: LABEL uses bin' lines; shader dumps while air_shaderdump=1 / token shaderdump)")


def air48_plugin(out):
    """air48 (2026-12-20): an A8 surface ('A008', MTLPixelFormatA8Unorm 1) read by a shader is copied in, as their 24/10
    road does for 80, 81, 70, 30 and 10. Round 75 (fetch75, pid 330): "!rwm surface texture: format 1, surface 'A008'
    750x1670 ... usage 0x1" and ~60-120 "no drawable: pixel format 1 ..." refusals (printed at powers of two) while the
    wallpaper gallery was open, whose shot shows its poster tiles empty: the import cannot lay A8 over the surface in
    place (750-byte rows, not a multiple of 64: Panfrost's pan_image_layout_init rejects linear imports with a row
    stride not 64-byte aligned on v7, src/panfrost/lib/pan_layout.c format_minimum_alignment), so QuartzCore got no
    texture at all. Copied in, it is the library's own A8 texture (air's format table: PIPE_FORMAT_A8_UNORM), refreshed
    whenever the surface's seed moves, one byte a texel."""
    metal = os.path.join(out, 'metal')
    imp = os.path.join(metal, 'import.cpp')
    sub_once(imp, "\t     shape.pixel_format == 30 || shape.pixel_format == 10) && air->texture_create != nullptr &&\n",
             "\t     shape.pixel_format == 30 || shape.pixel_format == 10 ||\n"
             "\t     shape.pixel_format == 1 /* ios-sweet air48: A8 */) && air->texture_create != nullptr &&\n")
    tx = os.path.join(metal, 'texture.cpp')
    sub_once(tx, "\tcase 10:\n\t\treturn 1;\n", "\tcase 10:\n\tcase 1:         /* ios-sweet air48: A8Unorm, one byte a texel */\n\t\treturn 1;\n")
    sub_once(tx, '"a surface is copied into formats 80, 81, 70, 30 and 10, not %u"',
             '"a surface is copied into formats 80, 81, 70, 30, 10 and 1, not %u"')
    print("patch-air plugin: air48 in (A8 surfaces copied in)")


def air51_mesa(tree):
    """air51 (2026-12-22): backboardd's crash of round 79 (write to the first byte past a mapping, memmove <- util_copy_rect
    <- panfrost_ptr_unmap <- rwa_texture_write, a surface being copied into its texture). A texture written whole 8 times
    (LAYOUT_CONVERT_THRESHOLD) goes from 16x16 tiles to rows, in the memory it has. Rows are aligned to 64 bytes, tiles to
    16 texels: with 1 or 2 bytes a texel (A8 since air48, LA08) and an unlucky width the rows need more than the tiles had.
    25.0.7 has only an assert there ("shouldn't increase memory usage..."), compiled out. Newer Mesa (26.3.2,
    pan_resource.c, the same place) makes a buffer of the right size; the same here, and where that fails the texture stays
    in tiles. "air51:" lines: each such texture (16 a process), and whether its rows would have left the buffer's pages
    (16 KB here) -- that is, crashed or written over a neighbour."""
    pr = os.path.join(tree, 'src', 'gallium', 'drivers', 'panfrost', 'pan_resource.c')
    sub_once(pr, """static void
panfrost_ptr_unmap(struct pipe_context *pctx, struct pipe_transfer *transfer)
{
""", r"""/* ios-sweet air51: a texture written whole again and again, from tiles to rows (patch-air.py air51_mesa). True: its
 * layout is rows now and its buffer holds them; false: left in tiles, no memory for the rows. */
#include <stdio.h>
static bool
sweet_air51_to_rows(struct panfrost_context *ctx, struct panfrost_resource *rsrc)
{
   extern void sweet_air_line(const char *text, size_t len);
   struct pipe_screen *screen = ctx->base.screen;
   struct panfrost_bo *bo = rsrc->bo;
   const uint64_t tiles = rsrc->image.layout.data_size;
   const size_t had = panfrost_bo_size(bo);

   panfrost_resource_setup(screen, rsrc, DRM_FORMAT_MOD_LINEAR, rsrc->image.layout.format);

   const uint64_t rows = rsrc->image.layout.data_size;
   if (rows <= had)
      return true;

   struct panfrost_bo *newbo =
      panfrost_bo_create(pan_device(screen), rows, bo->flags & ~PAN_BO_DELAY_MMAP, bo->label);
   static unsigned told;
   if (p_atomic_inc_return(&told) <= 16) {
      char line[240];
      int len = snprintf(line, sizeof(line),
                         "air51: a %ux%u %s texture goes from tiles to rows: %llu bytes in tiles, %llu in rows, its buffer "
                         "holds %llu: %s; the rows would have %s its 16 KB pages",
                         rsrc->base.width0, rsrc->base.height0, util_format_short_name(rsrc->base.format),
                         (unsigned long long)tiles, (unsigned long long)rows, (unsigned long long)had,
                         newbo ? "a larger one made" : "no larger one, left in tiles",
                         rows > ALIGN_POT((uint64_t)had, 16384) ? "LEFT" : "stayed in");
      if (len > 0)
         sweet_air_line(line, MIN2((size_t)len, sizeof(line) - 1));
   }
   if (!newbo) {
      panfrost_resource_setup(screen, rsrc, DRM_FORMAT_MOD_ARM_16X16_BLOCK_U_INTERLEAVED, rsrc->image.layout.format);
      return false;
   }
   /* the batches that use the old one hold it themselves */
   panfrost_bo_unreference(bo);
   rsrc->bo = newbo;
   rsrc->image.data.base = newbo->ptr.gpu;
   panfrost_dirty_state_all(ctx);
   return true;
}

static void
panfrost_ptr_unmap(struct pipe_context *pctx, struct pipe_transfer *transfer)
{
""")
    sub_once(pr, """            if (panfrost_should_linear_convert(ctx, prsrc, transfer)) {
               panfrost_resource_setup(screen, prsrc, DRM_FORMAT_MOD_LINEAR,
                                       prsrc->image.layout.format);

               /* converting the resource from tiled to linear and back
                * shouldn't increase memory usage...
                */
               assert(prsrc->image.layout.data_size <= panfrost_bo_size(bo));

               util_copy_rect(
""", """            if (panfrost_should_linear_convert(ctx, prsrc, transfer) &&
                sweet_air51_to_rows(ctx, prsrc)) {   /* ios-sweet air51 */
               bo = prsrc->bo;
               util_copy_rect(
""")
    print("patch-air mesa: air51 in (a texture going from tiles to rows gets the memory its rows need)")


def air54_mesa(tree):
    """air54 (2026-12-23): the tile sizes the GPU sorts triangles into. Every 16x16 tile walks all the triangles of the bins it
    lies in, and this GPU (Mali-G52 MC2) keeps bins of two sizes only (TILER_FEATURES, max levels 2). Mesa 25.0 began to
    choose them for GPUs with eight: it takes the largest that cover the target, here 512 and 1024 pixels (mask 0x60) for
    anything as tall as the screen, so a tile walks the triangles of a 512x512 square, 1024 tiles of it. Mesa 25.2 ("panfrost,
    panvk: spread hierarchy mask bits out when max_levels < 8") spreads them: 32 and 2048 pixels (0x82) for two; before 25.0
    it was 128 and 512 (0x28). Measured on the phone (round 80, kernel chain times by the chain tag): the battery widget's
    ring, 6 draws of 768 lines = 9216 small triangles in a pass that is otherwise 1.7 ms, 17-22 ms; ~1300 cycles a triangle.
    Here 25.2's masks; air.args "air_bins=0x60" (or another): that one always; "air_bins=0": as Mesa 25.0 (air_levels= is air38's). The
    abtest token "bins": four masks in turn, a quarter of a second each (0x82 0x84 0x88 0x28), for the process's first five
    minutes, to choose by the kernel's chain times; then 25.2's, so that what is seen on the phone is the real thing. The chain
    tag says each pass's (" h82"). "air54:" says what is used, and when the turns end."""
    pjh = os.path.join(tree, 'src', 'gallium', 'drivers', 'panfrost', 'pan_job.h')
    sub_once(pjh, "   struct pan_tiler_context tiler_ctx;\n",
             "   struct pan_tiler_context tiler_ctx;\n"
             "   unsigned sweet_levels;   /* ios-sweet air54: the hierarchy mask in it */\n")
    sub_once(pjh, "struct panfrost_batch {\n   struct panfrost_context *ctx;\n",
             "/* ios-sweet air54 (pan_job.c) */\n"
             "unsigned sweet_tiler_levels(unsigned width, unsigned height, unsigned max_levels);\n\n"
             "struct panfrost_batch {\n   struct panfrost_context *ctx;\n")
    pjm = os.path.join(tree, 'src', 'gallium', 'drivers', 'panfrost', 'pan_jm.c')
    sub_once(pjm, """      tiler.hierarchy_mask =
         pan_select_tiler_hierarchy_mask(batch->key.width,
                                         batch->key.height,
                                         dev->tiler_features.max_levels);
""", """      batch->sweet_levels = tiler.hierarchy_mask =   /* ios-sweet air54 */
         sweet_tiler_levels(batch->key.width, batch->key.height, dev->tiler_features.max_levels);
""")
    pj = os.path.join(tree, 'src', 'gallium', 'drivers', 'panfrost', 'pan_job.c')
    sub_once(pj, "static int\npanfrost_batch_init(struct panfrost_context *ctx,\n", r"""/* ios-sweet air54: which bin sizes (bit n: 16 << n pixels) a pass's triangles are sorted into (patch-air.py air54_mesa) */
#include <stdlib.h>
#include <string.h>
#include "util/os_time.h"
unsigned
sweet_tiler_levels(unsigned width, unsigned height, unsigned max_levels)
{
   extern void sweet_air_line(const char *text, size_t len);
   /* Mesa 25.2's, by how many the GPU has */
   static const uint8_t spread[8] = { 0, 0x80, 0x82, 0xa2, 0xaa, 0xea, 0xee, 0xfe };
   static const uint8_t in_turn[4] = { 0x82, 0x84, 0x88, 0x28 };
   static int32_t mode = -1;   /* -1 not read, 0 Mesa 25.0's, 1 25.2's, 2 in turn, 0x100 | mask: that one */
   static int64_t turns_end;   /* in turn: until then */
   const unsigned was = pan_select_tiler_hierarchy_mask(width, height, max_levels);

   if (max_levels == 0 || max_levels >= 8 || MAX2(width, height) > 2048)
      return was;

   int how = p_atomic_read(&mode);
   if (how < 0) {
      const char *phase = getenv("SWEET_AB_PHASE"), *asked;
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);
         text[n] = '\0';
         fclose(f);
      }
      how = 1;
      if (max_levels == 2 && phase != NULL && strstr(phase, "bins") != NULL)
         how = 2;
      asked = strstr(text, "air_bins=");
      if (asked != NULL) {
         unsigned long mask = strtoul(asked + strlen("air_bins="), NULL, 0);
         how = 0;
         if (mask != 0 && mask < 0x100 && util_bitcount(mask) <= max_levels)
            how = 0x100 | (int)mask;
      }
      if (how == 2)
         p_atomic_set(&turns_end, os_time_get() + 300 * INT64_C(1000000));
      if (p_atomic_cmpxchg(&mode, -1, how) == -1) {
         char line[200];
         int len = snprintf(line, sizeof(line),
                            "air54: the GPU sorts triangles into %u bin sizes: mask %#x for %ux%u, Mesa 25.0's was %#x%s",
                            max_levels, how == 0 ? was : how == 2 ? 0 : how == 1 ? spread[max_levels] : how & 0xff, width,
                            height, was, how == 2 ? " (for 300 s four in turn: 0x82 0x84 0x88 0x28)" : "");
         if (len > 0)
            sweet_air_line(line, MIN2((size_t)len, sizeof(line) - 1));
      }
      how = p_atomic_read(&mode);
   }
   if (how == 0)
      return was;
   if (how == 2) {
      const int64_t now = os_time_get();
      if (now < p_atomic_read(&turns_end))
         return in_turn[(now >> 18) & 3];
      if (p_atomic_cmpxchg(&mode, 2, 1) == 2) {
         static const char ended[] = "air54: the four in turn end here: mask 0x82 from now on";
         sweet_air_line(ended, sizeof(ended) - 1);
      }
      how = 1;
   }
   return how == 1 ? spread[max_levels] : (unsigned)how & 0xff;
}

static int
panfrost_batch_init(struct panfrost_context *ctx,
""")
    sub_once(pj, """         snprintf(tag + at, sizeof(tag) - at, " t%llu",
""", """         at += snprintf(tag + at, sizeof(tag) - at, " h%02x", batch->sweet_levels);   /* air54 */
         snprintf(tag + at, sizeof(tag) - at, " t%llu",
""")
    print("patch-air mesa: air54 in (triangles sorted into bins of 32 and 2048 pixels, as Mesa 25.2 for two levels)")


def air56_mesa(tree):
    """air56 (2026-12-23): the pass that scales the frame for the panel no longer loads the picture it is about to cover. Round 81's
    chain tags: that pass, one triangle over the whole 720x1604 target, every frame, is "rtLpw": p = the target's old picture read
    back into the tiles, 4.6 MB from linear memory, 1.2-1.5 ms in all. SweetMTLDriver asks MTLLoadActionDontCare; air18 takes DontCare
    as a clear for attachments after the first only (CoreAnimation's), so the first was loaded. Here a pass that is certainly that
    one -- one colour target of the panel's size, no depth, three vertices, the presented-size frame sampled -- begins with a clear,
    which costs nothing on a tiler and is wholly drawn over. Tag "rtLcw" then. air.args "air_noload=0": as before."""
    am = os.path.join(tree, 'src/compiler/air/air_metal.c')
    sub_once(am, """/* rwa_render_draw, before its framebuffer: the shadow pass names the frames to move; a draw into one moves it */
""", """/* ios-sweet air56: the pass that scales the presented frame into a target of the panel's size (SweetMTLDriver's airhook): it draws
 * all of its target, so what that held is not wanted */
static bool
sweet_air56_scaling(const struct rwa_draw *draw)
{
   static int on = -1;
   static uint32_t dims[4];   /* panel w, h, presented w, h */

   if (draw->color_count != 1 || draw->color[0] == NULL || draw->depth != NULL || draw->clear_color != NULL ||
       draw->sweet_clear_mask != 0 || draw->vertex_count != 3 || draw->index_buffer != NULL || draw->fragment.texture_count == 0 ||
       draw->fragment.textures[0] == NULL)
      return false;
   if (on < 0) {
      char text[1024] = "";
      uint32_t v[8] = { 0 };
      size_t n = sizeof(v);
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         text[fread(text, 1, sizeof(text) - 1, f)] = '\\0';
         fclose(f);
      }
      const int v_on = sysctlbyname("sweetmali.fbshadow", v, &n, NULL, 0) == 0 && n >= sizeof(v) && v[0] != 0 && v[2] != 0 &&
                       (v[0] != v[2] || v[1] != v[3]) && strstr(text, "air_noload=0") == NULL;
      memcpy(dims, v, sizeof(dims));
      sweet_air44_say("air56: the pass that scales %ux%u to %ux%u %s", v[2], v[3], v[0], v[1],
                      v_on ? "begins without loading the old picture" : "loads the old picture, as before");
      __atomic_store_n(&on, v_on, __ATOMIC_RELEASE);
   }
   const struct pipe_resource *to = draw->color[0]->res, *from = draw->fragment.textures[0]->res;

   return on && sweet_air44_big_bgra(to) && to->width0 == dims[0] && to->height0 == dims[1] && from != NULL &&
          from->width0 == dims[2] && from->height0 == dims[3];
}

/* rwa_render_draw, before its framebuffer: the shadow pass names the frames to move; a draw into one moves it */
""")
    sub_once(am, """      /* An aspect is cleared only if the attachment has it: clearing the stencil of a
""", """      if (sweet_air56_scaling(draw)) {   /* ios-sweet air56 */
         static const union pipe_color_union none;

         pipe->clear(pipe, PIPE_CLEAR_COLOR0, NULL, &none, 0.0, 0);
      }
      /* An aspect is cleared only if the attachment has it: clearing the stencil of a
""")
    print("patch-air mesa: air56 in (the pass that scales the frame for the panel does not load the old picture)")


def air61_mesa(tree):
    """air61 (2026-12-23): the backdrop of the whole screen copied at full size once its blur has gone, against the grain that stays
    on text for half a second after App Library -> home (Luca). What it is, how it is told and where the number is that does it:
    sweet_air_grain.c. Here its three calls: a texture made (on CoreAnimation's own thread: its Metal context is on the stack), a
    draw (its target, what it samples, its pipeline's name) and the end of a command buffer."""
    am = os.path.join(tree, 'src/compiler/air/air_metal.c')
    sub_once(am, """struct rwa_texture *
rwa_texture_create(struct rwa_device *device, const struct rwa_texture_shape *shape,
                   char *why, size_t why_size)
{
""", """#include "sweet_air_grain.h"   /* ios-sweet air61 */

/* which picture a texture is: the surface it was made over (two textures may be over one), else its own memory */
static const void *
sweet_air61_picture(const struct rwa_texture *t)
{
   return t->sweet_air44_id != 0 ? (const void *)(uintptr_t)t->sweet_air44_id : (const void *)t->res;
}

struct rwa_texture *
rwa_texture_create(struct rwa_device *device, const struct rwa_texture_shape *shape,
                   char *why, size_t why_size)
{
   if (shape != NULL)
      sweet_air61_look(shape->width, shape->height);   /* ios-sweet air61 */
""")
    sub_once(am, """uint64_t
rwa_flush_seq(struct rwa_device *device)
{
   RWA_GUARD();
""", """uint64_t
rwa_flush_seq(struct rwa_device *device)
{
   RWA_GUARD();
   sweet_air61_sent();   /* ios-sweet air61 */
""")
    sub_once(am, """int
rwa_finish(struct rwa_device *device, char *why, size_t why_size)
{
   RWA_GUARD();
""", """int
rwa_finish(struct rwa_device *device, char *why, size_t why_size)
{
   RWA_GUARD();
   sweet_air61_sent();   /* ios-sweet air61 */
""")
    sub_once(am, "      pipe->draw_vbo(pipe, &info, 0, NULL, &sc, 1);\n      t5 = os_time_get_nano();\n",
             """      if (draw->color_count != 0) {   /* ios-sweet air61 */
         const void *sampled[8];
         unsigned count = 0;

         for (unsigned i = 0; i < draw->fragment.texture_count && count < ARRAY_SIZE(sampled); i++) {
            if (draw->fragment.textures[i] != NULL)
               sampled[count++] = sweet_air61_picture(draw->fragment.textures[i]);
         }
         sweet_air61_draw(sweet_air61_picture(draw->color[0]), fb.width, fb.height, sampled, count, render->sweet_label);
      }
      pipe->draw_vbo(pipe, &info, 0, NULL, &sc, 1);
      sweet_air19_current_label = NULL;   /* (a copy drawn later has no name, and this pipeline may be gone by then) */
      t5 = os_time_get_nano();
""")
    print("patch-air mesa: air61 in (the whole screen's backdrop copied at full size once its blur has gone)")


def air62_mesa(tree):
    """air62 (2026-12-23): buffers over 64 KB in steps of an eighth of their power of two. Mesa rounds a buffer to 4 KB, and both the
    driver's own list of freed buffers (one at least as large, of the same power of two) and the kernel's (0173: the same size)
    then have nothing for a picture that grows a little every frame: the notification centre's list coming down asked the kernel
    for a new one of 3-5 MB each frame, zeroed and mapped, and gave the old one back (round 84, kernel 0217's counts; its last
    two late frames at every opening). In steps, three frames out of four get the one of a frame before. At most an eighth more
    memory for those, a sixteenth on average. Not the GPU's own heap (it grows by itself) nor shaders."""
    pb = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_bo.c')
    sub_once(pb, """   size = ALIGN_POT(size, 4096);
""", """   size = ALIGN_POT(size, 4096);
#ifdef SWEET_IOS
   /* ios-sweet air62: large ones in steps of an eighth of their power of two, so that one a little larger finds the last one */
   if (size > 65536 && !(flags & (PAN_BO_GROWABLE | PAN_BO_EXECUTE)))
      size = ALIGN_POT(size, (size_t)1 << (util_logbase2_64(size) - 3));
#endif
""")
    print("patch-air mesa: air62 in (buffers over 64 KB in steps of an eighth of their power of two)")


def air63_mesa(tree):
    """air63 (2026-12-23): each pass in the kernel's list of the GPU's work (/var/tmp/sweetdrm-chains.log) says what it draws: the
    names CoreAnimation gave the pipelines of its first and last draw, without their common beginning ("nXm_Tn11A2Xhf_Isrc"; the
    function they sample through is after "_T"). Until now only sizes: the 10 ms pass of the screen lighting up (round 83) had no
    name, and to give it one took a boot with air26's pass times, which cost frames. Only passes of 40,000 pixels and more."""
    pjh = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_job.h')
    sub_once(pjh, "   unsigned sweet_levels;   /* ios-sweet air54: the hierarchy mask in it */\n",
             "   unsigned sweet_levels;   /* ios-sweet air54: the hierarchy mask in it */\n"
             "   char sweet_name[2][28];  /* ios-sweet air63: its first and last draw's pipelines, as CoreAnimation names them */\n")
    cs = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_cmdstream.c')
    sub_once(cs, "   JOBX(launch_draw)(batch, info, drawid_offset, draw, vertex_count);\n   batch->draw_count++;\n}\n",
             """#ifdef SWEET_IOS
   {  /* ios-sweet air63: the pass's name in the kernel's list of the GPU's work */
      extern const char *sweet_air19_current_label;
      const char *name = sweet_air19_current_label;

      if (name != NULL && batch->key.width * batch->key.height >= 40000) {
         if (strncmp(name, "PBGRA", 5) == 0)
            name += 5;
         char *to = batch->sweet_name[batch->sweet_name[0][0] != '\\0'];
         strncpy(to, name, sizeof(batch->sweet_name[0]) - 1);   /* (the batch is zeroed when it ends) */
      }
   }
#endif
   JOBX(launch_draw)(batch, info, drawid_offset, draw, vertex_count);
   batch->draw_count++;
}
""")
    sub_once(cs, '#include "util/u_viewport.h"\n', '#include "util/u_viewport.h"\n#include <string.h>   /* ios-sweet air63 */\n')
    pj = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_job.c')
    sub_once(pj, """         at += snprintf(tag + at, sizeof(tag) - at, " h%02x", batch->sweet_levels);   /* air54 */
""", """         at += snprintf(tag + at, sizeof(tag) - at, " h%02x", batch->sweet_levels);   /* air54 */
         if (batch->sweet_name[0][0] != '\\0' && at < (int)sizeof(tag) - 80) {   /* air63 */
            const bool two = batch->sweet_name[1][0] != '\\0' && strcmp(batch->sweet_name[0], batch->sweet_name[1]) != 0;

            at += snprintf(tag + at, sizeof(tag) - at, " n%s%s%s", batch->sweet_name[0], two ? "~" : "",
                           two ? batch->sweet_name[1] : "");
         }
""")
    print("patch-air mesa: air63 in (each pass's name in the kernel's list of the GPU's work)")


def air65_mesa(tree):
    """air65, air66 (2026-12-23): what has not changed on the screen is kept and not drawn again (sweet_air_keep.h, which says how
    and why it is right). Here only its hooks in air_metal.c: numbers that say when a texture was last written, what each stage
    loads, every call that uses the context or lets go of something told first, and rwa_render_draw behind it. air61's look at
    each draw moves out of the drawing function with it: it must see the draws as CoreAnimation made them."""
    a = os.path.join(tree, 'src', 'compiler', 'air', 'air_metal.c')

    # what it keeps on the library's objects
    sub_once(a, "   struct rwa_argbuf_encoding *encodings;\n   struct rwa_buffer *next_encoded;\n   bool listed;\n};\n",
             "   struct rwa_argbuf_encoding *encodings;\n   struct rwa_buffer *next_encoded;\n   bool listed;\n\n"
             "   bool sweet_gpu_writes;   /* ios-sweet air65: the GPU may have written into it: what the processor reads may be old */\n};\n")
    sub_once(a, "   uint32_t sweet_air44_id;\n   int sweet_air44_state;\n};\n",
             "   uint32_t sweet_air44_id;\n   int sweet_air44_state;\n\n"
             "   /* ios-sweet air65: its number, never given twice, and that of the last write into it */\n"
             "   uint64_t sweet_number, sweet_written;\n};\n")
    sub_once(a, "   void *cso_compare;   /* the same state with the comparison switched on */\n};\n",
             "   void *cso_compare;   /* the same state with the comparison switched on */\n"
             "   uint64_t sweet_number;   /* ios-sweet air65 */\n};\n\n"
             "/* ios-sweet air65: what has not changed on the screen is kept, its first part */\n"
             "#define SWEET_KEEP_PART 1\n#include \"sweet_air_keep.h\"\n#undef SWEET_KEEP_PART\n")
    sub_once(a, "   char sweet_label[80];              /* ios-sweet air19: CoreAnimation's label, without its prefix */\n};\n",
             "   char sweet_label[80];              /* ios-sweet air19: CoreAnimation's label, without its prefix */\n"
             "   uint64_t sweet_number;             /* ios-sweet air65: never given twice */\n"
             "   struct sweet_keep_stage sweet_loads[2];   /* ... and what its fragment and its vertex stage load */\n};\n")

    # numbers
    sub_once(a, "   texture->shader_read = read;\n   texture->shader_write = write;\n",
             "   texture->shader_read = read;\n   texture->shader_write = write;\n"
             "   texture->sweet_number = texture->sweet_written = sweet_keep_next();   /* ios-sweet air65 */\n")
    sub_once(a, "   sampler->device = device;\n   sampler->cso = ",
             "   sampler->device = device;\n   sampler->sweet_number = sweet_keep_next();   /* ios-sweet air65 */\n   sampler->cso = ")
    sub_once(a, "   render->device = device;\n",
             "   render->device = device;\n   render->sweet_number = sweet_keep_next();   /* ios-sweet air65 */\n")
    sub_once(a, "   if (info)\n      note_constant_reads(clone, info);\n",
             "   if (info)\n      note_constant_reads(clone, info);\n   sweet_keep_look(clone);   /* ios-sweet air65 */\n")
    sub_once(a, "   if (!render->fs_cso)\n      goto fail;\n",
             "   if (!render->fs_cso)\n      goto fail;\n   render->sweet_loads[0] = sweet_keep_last;   /* ios-sweet air65 */\n")
    sub_once(a, "   if (render->generated_vertex || nocompact)\n      for (unsigned i = 0; i < 16; i++)\n",
             "   render->sweet_loads[1] = sweet_keep_last;   /* ios-sweet air65 */\n"
             "   if (render->generated_vertex || nocompact)\n      for (unsigned i = 0; i < 16; i++)\n")

    # what writes a texture or a buffer, and what lets go of something a held draw may use
    sub_once(a, "   if (!t)\n      return -1;\n   for (unsigned i = 0; i < 4; i++)\n      if (channels[i] > 5)\n         return -1;\n",
             "   if (!t)\n      return -1;\n   for (unsigned i = 0; i < 4; i++)\n      if (channels[i] > 5)\n         return -1;\n"
             "   sweet_keep_touches(t);   /* ios-sweet air65 */\n   t->sweet_written = sweet_keep_next();\n")
    sub_once(a, "   sweet_air44_forget(texture);   /* ios-sweet air44 */\n",
             "   sweet_keep_touches(texture);   /* ios-sweet air65 */\n   sweet_air44_forget(texture);   /* ios-sweet air44 */\n")
    sub_once(a, "   if (!bytes) {\n      say(why, why_size, \"no bytes to write into a texture\");\n      return -1;\n   }\n",
             "   if (!bytes) {\n      say(why, why_size, \"no bytes to write into a texture\");\n      return -1;\n   }\n"
             "   sweet_keep_touches(texture);   /* ios-sweet air65 */\n   texture->sweet_written = sweet_keep_next();\n")
    sub_once(a, "      say(why, why_size, \"a texture copy without two textures\");\n      return -1;\n   }\n",
             "      say(why, why_size, \"a texture copy without two textures\");\n      return -1;\n   }\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n   dst->sweet_written = sweet_keep_next();\n")
    sub_once(a, "   unsigned mask = 0;\n   union pipe_color_union clear = { 0 };\n\n   for (unsigned i = 0; i < color_count && i < PIPE_MAX_COLOR_BUFS; i++) {\n"
                "      struct rwa_texture *t = color[i];\n\n      if (!t || !t->res)\n         continue;\n",
             "   unsigned mask = 0;\n   union pipe_color_union clear = { 0 };\n\n   sweet_keep_ends();   /* ios-sweet air65 */\n"
             "   for (unsigned i = 0; i < color_count && i < PIPE_MAX_COLOR_BUFS; i++) {\n"
             "      struct rwa_texture *t = color[i];\n\n      if (!t || !t->res)\n         continue;\n"
             "      t->sweet_written = sweet_keep_next();\n")
    sub_once(a, "   if (depth && depth->res) {\n      if (!depth->rt)\n",
             "   if (depth && depth->res) {\n      depth->sweet_written = sweet_keep_next();\n      if (!depth->rt)\n")
    sub_once(a, "      say(why, why_size, \"a buffer copy of %zu bytes outside its buffers\", size);\n      return -1;\n   }\n",
             "      say(why, why_size, \"a buffer copy of %zu bytes outside its buffers\", size);\n      return -1;\n   }\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n   dst->sweet_gpu_writes = true;\n")
    sub_once(a, "      say(why, why_size, \"a fill of %zu bytes outside its buffer\", size);\n      return -1;\n   }\n",
             "      say(why, why_size, \"a fill of %zu bytes outside its buffer\", size);\n      return -1;\n   }\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n   buffer->sweet_gpu_writes = true;\n")
    sub_once(a, "      say(why, why_size, \"mipmaps for no texture\");\n      return -1;\n   }\n",
             "      say(why, why_size, \"mipmaps for no texture\");\n      return -1;\n   }\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n   texture->sweet_written = sweet_keep_next();\n")
    sub_once(a, "      say(why, why_size, \"nowhere to read a texture into\");\n      return -1;\n   }\n",
             "      say(why, why_size, \"nowhere to read a texture into\");\n      return -1;\n   }\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n")
    sub_once(a, "      say(why, why_size, \"a depth read that asks for neither aspect\");\n      return -1;\n   }\n",
             "      say(why, why_size, \"a depth read that asks for neither aspect\");\n      return -1;\n   }\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n")
    sub_once(a, "   if (!buffer)\n      return;\n   /* Out of every argument-buffer record that named it,",
             "   if (!buffer)\n      return;\n   sweet_keep_touches(buffer);   /* ios-sweet air65 */\n"
             "   /* Out of every argument-buffer record that named it,")
    sub_once(a, "   argbuf_scrub(sampler->device, NULL, NULL, sampler);\n",
             "   sweet_keep_touches(sampler);   /* ios-sweet air65 */\n   argbuf_scrub(sampler->device, NULL, NULL, sampler);\n")
    sub_once(a, "   if (!render)\n      return;\n   struct pipe_context *pipe = render->device->pipe;\n",
             "   if (!render)\n      return;\n   sweet_keep_touches(render);   /* ios-sweet air65 */\n"
             "   struct pipe_context *pipe = render->device->pipe;\n")
    sub_once(a, "         if (r->write)\n            writable |= 1u << r->index;\n         break;\n",
             "         if (r->write) {\n            writable |= 1u << r->index;\n"
             "            b->sweet_gpu_writes = true;   /* ios-sweet air65 */\n         }\n         break;\n")
    sub_once(a, "      case AIR_RESOURCE_IMAGE:\n         images[r->index] = (struct pipe_image_view){\n",
             "      case AIR_RESOURCE_IMAGE:\n         if (r->write)\n"
             "            t->sweet_written = sweet_keep_next();   /* ios-sweet air65 */\n"
             "         images[r->index] = (struct pipe_image_view){\n")

    # what uses the context: what is held goes first
    sub_once(a, "   RWA_GUARD();\n   struct rwa_device *device = compute->device;\n",
             "   RWA_GUARD();\n   sweet_keep_ends();   /* ios-sweet air65 */\n   struct rwa_device *device = compute->device;\n")
    sub_once(a, "rwa_flush_seq(struct rwa_device *device)\n{\n   RWA_GUARD();\n",
             "rwa_flush_seq(struct rwa_device *device)\n{\n   RWA_GUARD();\n   sweet_keep_ends();   /* ios-sweet air65 */\n")
    sub_once(a, "rwa_finish(struct rwa_device *device, char *why, size_t why_size)\n{\n   RWA_GUARD();\n",
             "rwa_finish(struct rwa_device *device, char *why, size_t why_size)\n{\n   RWA_GUARD();\n"
             "   sweet_keep_ends();   /* ios-sweet air65 */\n")
    sub_once(a, "   if (!device)\n      return;\n   if (device->default_sampler)\n",
             "   if (!device)\n      return;\n   sweet_keep_forgets(device);   /* ios-sweet air65 */\n   if (device->default_sampler)\n")

    # the drawing function: its own name for the pass before, known to keep_paint too; the targets written; air61 out of it
    sub_once(a, "int\nrwa_render_draw(struct rwa_render *render, const struct rwa_draw *draw,\n                char *why, size_t why_size)\n{\n   RWA_GUARD();\n",
             "static struct pipe_surface *sweet_pass_cbuf, *sweet_pass_zs;   /* ios-sweet air65: (rwa_render_draw's own before) */\n\n"
             "static int\nrwa_render_draw_now(struct rwa_render *render, const struct rwa_draw *draw,\n"
             "                    char *why, size_t why_size)\n{\n   RWA_GUARD();\n")
    sub_once(a, "      static struct pipe_surface *last_cbuf, *last_zs;\n"
                "      if ((fb.nr_cbufs ? fb.cbufs[0] : NULL) != last_cbuf || fb.zsbuf != last_zs) {\n"
                "         if (last_cbuf || last_zs) {\n",
             "      if ((fb.nr_cbufs ? fb.cbufs[0] : NULL) != sweet_pass_cbuf || fb.zsbuf != sweet_pass_zs) {\n"
             "         if (sweet_pass_cbuf || sweet_pass_zs) {\n")
    sub_once(a, "         last_cbuf = fb.nr_cbufs ? fb.cbufs[0] : NULL;\n         last_zs = fb.zsbuf;\n",
             "         sweet_pass_cbuf = fb.nr_cbufs ? fb.cbufs[0] : NULL;\n         sweet_pass_zs = fb.zsbuf;\n")
    sub_once(a, """      if (draw->color_count != 0) {   /* ios-sweet air61 */
         const void *sampled[8];
         unsigned count = 0;

         for (unsigned i = 0; i < draw->fragment.texture_count && count < ARRAY_SIZE(sampled); i++) {
            if (draw->fragment.textures[i] != NULL)
               sampled[count++] = sweet_air61_picture(draw->fragment.textures[i]);
         }
         sweet_air61_draw(sweet_air61_picture(draw->color[0]), fb.width, fb.height, sampled, count, render->sweet_label);
      }
""", """      for (unsigned i = 0; i < draw->color_count; i++)   /* ios-sweet air65 */
         draw->color[i]->sweet_written = sweet_keep_next();
      if (draw->depth != NULL)
         draw->depth->sweet_written = sweet_keep_next();
""")
    s = rd(a)
    s += r"""
/* ios-sweet air65: what has not changed on the screen is kept, its second part */
#define SWEET_KEEP_PART 2
#include "sweet_air_keep.h"
#undef SWEET_KEEP_PART

int
rwa_render_draw(struct rwa_render *render, const struct rwa_draw *draw, char *why, size_t why_size)
{
   RWA_GUARD();
   if (draw != NULL && draw->color != NULL && draw->color_count != 0 && draw->color[0] != NULL) {   /* ios-sweet air61 */
      const unsigned level = draw->color_level != NULL ? draw->color_level[0] : 0;
      const void *sampled[8];
      unsigned count = 0;

      for (unsigned i = 0; i < draw->fragment.texture_count && count < ARRAY_SIZE(sampled); i++) {
         if (draw->fragment.textures[i] != NULL)
            sampled[count++] = sweet_air61_picture(draw->fragment.textures[i]);
      }
      sweet_air61_draw(sweet_air61_picture(draw->color[0]), u_minify(draw->color[0]->res->width0, level),
                       u_minify(draw->color[0]->res->height0, level), sampled, count, render->sweet_label);
   }
   return sweet_keep_draw(render, draw, why, why_size);
}
"""
    wr(a, s)
    print("patch-air mesa: air65, air66 in (what has not changed on the screen is kept and not drawn again)")


def air50_mesa(tree):
    """air50 (2026-12-20): the draws around a destination-out draw, for the battery's double bolt (Luca 19/12: a second,
    bigger all-white bolt right of the battery; still in round 75's shots). The charging bolt's knock-out is drawn with
    QuartzCore's destination-out pipelines ("Bdot": rgb 0/5 = zero, one minus source alpha), mostly into its second
    colour target ("A2S1": writes 0x2), which a later draw reads back by framebuffer fetch ("M1", reads 0x2). Before
    each direct draw a ring keeps the last 24 (label, pass target, what the shader writes and reads, each of the first
    two targets' blend and write mask, vertices, scissor, viewport); the first time a draw's label has "Bdot", and
    again for up to 4 such draws a process, the ring is written out with the 12 draws that follow: "air50:" lines."""
    cs = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_cmdstream.c')
    sub_once(cs, '#include "util/u_viewport.h"\n', '#include "util/u_viewport.h"\n#include <math.h>   /* ios-sweet air50 */\n#include <string.h>\n')
    sub_once(cs, "   JOBX(launch_draw)(batch, info, drawid_offset, draw, vertex_count);\n",
             r"""   {  /* ios-sweet air50: the draws around a destination-out one */
      extern const char *sweet_air19_current_label;
      extern void sweet_air_line(const char *text, size_t len);
      static simple_mtx_t lock50 = SIMPLE_MTX_INITIALIZER;
      static char ring[24][300];
      static unsigned head50, dumps50, after50, seq50;
      const char *label50 = sweet_air19_current_label ? sweet_air19_current_label : "(unnamed)";
      const struct pipe_framebuffer_state *pfb = &ctx->pipe_framebuffer;
      const struct pipe_blend_state *bs = ctx->blend ? &ctx->blend->base : NULL;
      const struct pipe_scissor_state *sc = &ctx->scissor;
      const struct pipe_viewport_state *vp = &ctx->pipe_viewport;
      struct panfrost_compiled_shader *fs50 = ctx->prog[PIPE_SHADER_FRAGMENT];
      char rt[2][48];
      char line[300];

      for (unsigned i = 0; i < 2; i++) {
         const struct pipe_rt_blend_state *b = bs ? &bs->rt[bs->independent_blend_enable ? i : 0] : NULL;
         if (b)
            snprintf(rt[i], sizeof(rt[i]), "%s%u/%u/%u a%u/%u/%u m%x", b->blend_enable ? "on " : "off ",
                     (unsigned)b->rgb_func, (unsigned)b->rgb_src_factor, (unsigned)b->rgb_dst_factor,
                     (unsigned)b->alpha_func, (unsigned)b->alpha_src_factor, (unsigned)b->alpha_dst_factor,
                     (unsigned)b->colormask);
         else
            snprintf(rt[i], sizeof(rt[i]), "-");
      }
      const float vx0 = vp->translate[0] - fabsf(vp->scale[0]), vx1 = vp->translate[0] + fabsf(vp->scale[0]);
      const float vy0 = vp->translate[1] - fabsf(vp->scale[1]), vy1 = vp->translate[1] + fabsf(vp->scale[1]);
      int n = snprintf(line, sizeof(line),
                       "%s fb %ux%u (%p) batch %p, fs writes 0x%x reads 0x%x, rt0 [%s] rt1 [%s], %u vertices x%u, "
                       "scissor %s%u,%u-%u,%u, viewport %.0f,%.0f-%.0f,%.0f",
                       label50, (unsigned)pfb->width, (unsigned)pfb->height,
                       pfb->nr_cbufs > 0 && pfb->cbufs[0] ? (void *)pfb->cbufs[0]->texture : NULL, (void *)batch,
                       fs50 ? (unsigned)fs50->info.fs.outputs_written : 0,
                       fs50 ? (unsigned)fs50->info.fs.outputs_read : 0, rt[0], rt[1], (unsigned)draw->count,
                       (unsigned)info->instance_count, ctx->rasterizer && ctx->rasterizer->base.scissor ? "" : "off ",
                       (unsigned)sc->minx, (unsigned)sc->miny, (unsigned)sc->maxx, (unsigned)sc->maxy, vx0, vy0, vx1,
                       vy1);

      simple_mtx_lock(&lock50);
      seq50++;
      if (n > 0) {
         if (after50 > 0) {
            char out[340];
            int m = snprintf(out, sizeof(out), "air50: +%u %s", seq50, line);
            after50--;
            if (m > 0)
               sweet_air_line(out, (size_t)MIN2(m, (int)sizeof(out) - 1));
         } else if (dumps50 < 4 && strstr(label50, "Bdot") != NULL) {
            dumps50++;
            char out[340];
            int m = snprintf(out, sizeof(out), "air50: destination-out draw %u (%u of 4 this process), the 24 before:",
                             seq50, dumps50);
            if (m > 0)
               sweet_air_line(out, (size_t)MIN2(m, (int)sizeof(out) - 1));
            for (unsigned k = 0; k < 24; k++) {
               const char *old = ring[(head50 + k) % 24];
               if (old[0]) {
                  m = snprintf(out, sizeof(out), "air50: -%u %s", 24 - k, old);
                  if (m > 0)
                     sweet_air_line(out, (size_t)MIN2(m, (int)sizeof(out) - 1));
               }
            }
            m = snprintf(out, sizeof(out), "air50: >%u %s", seq50, line);
            if (m > 0)
               sweet_air_line(out, (size_t)MIN2(m, (int)sizeof(out) - 1));
            after50 = 12;
         }
         snprintf(ring[head50], sizeof(ring[head50]), "%s", line);
         head50 = (head50 + 1) % 24;
      }
      simple_mtx_unlock(&lock50);
   }
   JOBX(launch_draw)(batch, info, drawid_offset, draw, vertex_count);
""")
    print("patch-air mesa: air50 in (the draws around a destination-out draw)")


def air43_plugin(out):
    """air43 (2026-12-20), step 3 (CoreAnimation and the CPU), the plug-in's half: two measures of where CoreAnimation
    waits for a frame before starting the next (air39: about half of the frames in motion are made within 4 ms after
    the frame before is done).
    1. -waitUntilCompleted / -waitUntilScheduled called by CoreAnimation itself (not by the completion queue below):
       "air43: waits by the caller in 10 s: N waitUntilCompleted, X ms in all, longest Y ms, first on thread T; N
       waitUntilScheduled" every 10 s with any.
    2. abtest token "earlydone" (or air.args "air_earlydone=1"), a measurement and not a mode, as HakiOS-MTK 8804597's
       rwm_early_done=1: a buffer's completed handlers delivered as soon as its work is submitted, before the GPU is
       done. The buffer and every resource its draws name stay held until the real fence (its works keep them, the
       completion block keeps the buffer), so nothing is freed early; CoreAnimation may however write into a buffer
       the GPU is still to read (a frame drawn wrong now and then). If the window server waits for completion, its
       frames come sooner in that phase (air39's "made before the frame before was done" goes up)."""
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, """/* (the fence, and why it is the whole point: src/metal/cmdbuf.cpp) */
- (void)waitUntilCompleted
{
	char why[512] = { 0 };

	if (rwm_command_wait_completed(&_core, [[_queue device] mesaDevice], why, sizeof(why)) != 0) {""",
             """/* ios-sweet air43: the waits CoreAnimation makes itself (not the completion queue's), counted for 10 s */
static __thread int sweet_air43_in_completions;
static pthread_mutex_t sweet_air43_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t sweet_air43_from, sweet_air43_n, sweet_air43_ns, sweet_air43_max, sweet_air43_sched;
static char sweet_air43_thread[64];

static uint64_t
sweet_air43_now(void)
{
	return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static void
sweet_air43_waited(uint64_t ns, int scheduled)
{
	const uint64_t now = sweet_air43_now();

	pthread_mutex_lock(&sweet_air43_lock);
	if (sweet_air43_from == 0) {
		sweet_air43_from = now;
	}
	if (scheduled) {
		sweet_air43_sched++;
	} else {
		if (sweet_air43_n++ == 0) {
			pthread_getname_np(pthread_self(), sweet_air43_thread, sizeof(sweet_air43_thread));
		}
		sweet_air43_ns += ns;
		if (ns > sweet_air43_max) {
			sweet_air43_max = ns;
		}
	}
	if (now - sweet_air43_from >= 10000000000ull) {
		rw_print("air43: waits by the caller in 10 s: %llu waitUntilCompleted, %.1f ms in all, longest %.1f ms, first "
			 "on thread \\"%s\\"; %llu waitUntilScheduled\\n", (unsigned long long)sweet_air43_n,
			 sweet_air43_ns / 1e6, sweet_air43_max / 1e6, sweet_air43_thread,
			 (unsigned long long)sweet_air43_sched);
		sweet_air43_from = now;
		sweet_air43_n = sweet_air43_ns = sweet_air43_max = sweet_air43_sched = 0;
		sweet_air43_thread[0] = 0;
	}
	pthread_mutex_unlock(&sweet_air43_lock);
}

/* ios-sweet air43: the completed handlers before the GPU is done (abtest token "earlydone", air_earlydone=1) */
static int
sweet_air43_early(void)
{
	static int early = -1;

	if (early < 0) {
		const char *phase = getenv("SWEET_AB_PHASE");

		early = rwm_boot_arg("air_earlydone=1") || (phase != NULL && strstr(phase, "earlydone") != NULL);
		rw_print("air43: completed handlers %s\\n", early ? "delivered at submission, BEFORE the GPU is done (earlydone: "
			 "a measurement)" : "after the GPU is done, as before");
	}
	return early;
}

/* (the fence, and why it is the whole point: src/metal/cmdbuf.cpp) */
- (void)waitUntilCompleted
{
	char why[512] = { 0 };
	const uint64_t sweet_from = sweet_air43_in_completions ? 0 : sweet_air43_now();   /* ios-sweet air43 */
	const int sweet_rc = rwm_command_wait_completed(&_core, [[_queue device] mesaDevice], why, sizeof(why));

	if (sweet_from != 0) {
		sweet_air43_waited(sweet_air43_now() - sweet_from, 0);
	}
	if (sweet_rc != 0) {""")
    sub_once(hm, """- (void)waitUntilScheduled
{
	rwm_command_wait_scheduled(&_core);""", """- (void)waitUntilScheduled
{
	sweet_air43_waited(0, 1);       /* ios-sweet air43 */
	rwm_command_wait_scheduled(&_core);""")
    sub_once(hm, """		[self retain];
		[scheduled release];
		dispatch_async(completions, ^{
			[self waitUntilCompleted];
			[self hakiosReleaseSampled];
			for (id handler in completed) {
				[self hakiosDeliver:(void (^)(id))handler];
			}
			[completed release];
			[self release];
		});
		return;""", """		[self retain];
		[scheduled release];
		/* ios-sweet air43: earlydone, the handlers now; the buffer (and what its works hold) until the fence below */
		const int sweet_early = sweet_air43_early();

		if (sweet_early) {
			for (id handler in completed) {
				[self hakiosDeliver:(void (^)(id))handler];
			}
		}
		dispatch_async(completions, ^{
			sweet_air43_in_completions = 1;
			[self waitUntilCompleted];
			sweet_air43_in_completions = 0;
			[self hakiosReleaseSampled];
			if (!sweet_early) {
				for (id handler in completed) {
					[self hakiosDeliver:(void (^)(id))handler];
				}
			}
			[completed release];
			[self release];
		});
		return;""")
    sub_once(hm, """		 * handler will read. */
		[self waitUntilCompleted];
	}""", """		 * handler will read. */
		sweet_air43_in_completions = 1;   /* ios-sweet air43: not a wait of the caller's */
		[self waitUntilCompleted];
		sweet_air43_in_completions = 0;
	}""")
    print("patch-air plugin: air43 in (CoreAnimation's own waits counted; earlydone token)")


def air22_plugin(out):
    """air22, the plug-in's half (HakiOS-MTK 1bbe2d5's rw_apply_swizzle): a descriptor's swizzle onto the texture made
    from it, for -newTextureWithDescriptor: and for a surface's texture. "air22: texture fmt F WxH swizzled R G B A"
    for the first 16 that are not the identity, so a fetch says whether CoreAnimation 16.7 uses them at all."""
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, """/* whether the lookup below may settle for a pipeline that differs by a blend mode: only once""",
             """/* ios-sweet air22 (HakiOS-MTK 1bbe2d5): a descriptor's MTLTextureSwizzleChannels onto the library's texture --
 * dropped until now, so an image whose alpha CoreAnimation swizzles from One read its X byte as alpha */
static void
sweet_air22_swizzle(struct rwa_texture *texture, MTLTextureDescriptor *descriptor, unsigned format, unsigned w, unsigned h,
		    const char *what)
{
	static int (*set)(struct rwa_texture *, const unsigned char *);
	static int looked;
	static unsigned said;

	if (texture == NULL || descriptor == nil || ![descriptor respondsToSelector:@selector(swizzle)]) {
		return;
	}
	MTLTextureSwizzleChannels sw = [descriptor swizzle];
	const unsigned char channels[4] = { (unsigned char)sw.red, (unsigned char)sw.green, (unsigned char)sw.blue,
					    (unsigned char)sw.alpha };

	if (channels[0] == 2 && channels[1] == 3 && channels[2] == 4 && channels[3] == 5) {
		return;
	}
	if (!looked) {
		looked = 1;
		set = (int (*)(struct rwa_texture *, const unsigned char *))dlsym(rwm_air()->handle, "rwa_texture_set_swizzle");
		if (set == NULL) {
			rwm_print("air22: the compiler library has no rwa_texture_set_swizzle: swizzles dropped\\n");
		}
	}
	int rc = set != NULL ? set(texture, channels) : -1;
	if (said < 16) {
		said++;
		rwm_print("air22: texture fmt %u %ux%u swizzled %u %u %u %u (%s)%s\\n", format, w, h, channels[0], channels[1],
			  channels[2], channels[3], what, rc == 0 ? "" : " NOT TAKEN");
	}
}

/* whether the lookup below may settle for a pipeline that differs by a blend mode: only once""")
    sub_once(hm, """	if (texture == NULL) {
		rw_print("%s\\n", why);
		return nil;
	}
	return [[HakiosMetalTexture alloc] initWithHakiosDevice:self
							 texture:texture
							   shape:&shape];
}
""", """	if (texture == NULL) {
		rw_print("%s\\n", why);
		return nil;
	}
	sweet_air22_swizzle(texture, descriptor, shape.pixel_format, shape.width, shape.height, "descriptor");
	return [[HakiosMetalTexture alloc] initWithHakiosDevice:self
							 texture:texture
							   shape:&shape];
}
""")
    sub_once(hm, """	HakiosMetalTexture *made = [[HakiosMetalTexture alloc] initWithHakiosDevice:self core:core];
""", """	sweet_air22_swizzle(rwm_texture_mesa(core), d, shape.pixel_format, shape.width, shape.height, "surface");
	HakiosMetalTexture *made = [[HakiosMetalTexture alloc] initWithHakiosDevice:self core:core];
""")
    print("patch-air plugin: air22 in (descriptor swizzles onto the library's textures)")


def air21_plugin(out):
    """air21 (2026-12-13), with the constants that now reach QuartzCore's own functions (157adaa's hooks, plugin()):
    1. HakiOS-MTK a8ad3e2 (19 November): the warm-up hands over a pipeline only for the constants asked for, and a
       recipe is recorded unless its whole text (label, shape, constants) is there. Our warm-up's recipes of the
       uber-shader were all recorded with no constant; matched by label and shape alone (rwm_warm_take) they would be
       handed out for the draws that now ask with constants -- the old pipeline again.
    2. Up to 128 constants a stage in a recipe, as theirs since 00e3adb: "cut at 32 it built another shader than the
       60-constant one asked for, and the home screen came out black whenever such a pipeline was taken".
    3. air.args "air_noconst=1": every pipeline built with no constant again (air20's way), the way back without a
       build. "air21: LABEL: N vertex and M fragment constants (VERTEX, FRAGMENT)" for the first 60 pipelines built
       from QuartzCore's own functions."""
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, """	NSDictionary *kept = function != nil
	    ? objc_getAssociatedObject(function, sel_registerName("hakiosFunctionConstants")) : nil;
	unsigned n = 0;
""", """	NSDictionary *kept = function != nil
	    ? objc_getAssociatedObject(function, sel_registerName("hakiosFunctionConstants")) : nil;
	unsigned n = 0;

	if (rwm_boot_arg("air_noconst=1")) {       /* ios-sweet air21: no constant, as before 157adaa's hooks */
		return 0;
	}
""")
    sub_once(hm, """	struct rwa_constant vc[128], fc[128];
	char why[512] = { 0 };

	if (!rwm_render_prepare(label, &shape, vd != nil, &render, &info)) {""", """	struct rwa_constant vc[128], fc[128];
	char why[512] = { 0 };
	/* ios-sweet air21 (HakiOS-MTK a8ad3e2): the constants before the warm-up is asked -- a recipe of the same label
	 * built with others is not this pipeline */
	const unsigned nv = from_plib ? 0 : rw_function_constants(vertex, vc, 128);
	const unsigned nf = from_plib ? 0 : rw_function_constants(fragment, fc, 128);

	if (!from_plib) {
		static unsigned said21;

		if (said21 < 60) {
			said21++;
			rwm_print("air21: %s: %u vertex and %u fragment constants (%s, %s)\\n", label != NULL ? label : "?", nv, nf,
				  vertex != nil ? [[vertex name] UTF8String] : "-", fragment != nil ? [[fragment name] UTF8String] : "-");
		}
	}

	if (!rwm_render_prepare(label, &shape, vd != nil, vc, nv, fc, nf, &render, &info)) {""")
    sub_once(hm, """			.vertex_constant_count = from_plib ? 0 : rw_function_constants(vertex, vc, 128),
			.fragment_constant_count = from_plib ? 0 : rw_function_constants(fragment, fc, 128),""",
             """			.vertex_constant_count = nv,
			.fragment_constant_count = nf,""")

    pc = os.path.join(out, 'metal', 'pipeline.cpp')
    sub_once(pc, """rwm_render_prepare(const char *label, struct rwa_render_shape *shape, bool has_vertex_descriptor,
		   struct rwa_render **render, struct rwa_render_info *info)
{""", """rwm_render_prepare(const char *label, struct rwa_render_shape *shape, bool has_vertex_descriptor,
		   const struct rwa_constant *vc, unsigned nv, const struct rwa_constant *fc, unsigned nf,
		   struct rwa_render **render, struct rwa_render_info *info)
{""")
    sub_once(pc, "rwm_warm_take(label, shape, render, info)", "rwm_warm_take(label, shape, vc, nv, fc, nf, render, info)")

    rh = os.path.join(out, 'metal', 'rwm.h')
    sub_once(rh, """bool rwm_render_prepare(const char *label, struct rwa_render_shape *shape, bool has_vertex_descriptor,
			struct rwa_render **render, struct rwa_render_info *info);""", """bool rwm_render_prepare(const char *label, struct rwa_render_shape *shape, bool has_vertex_descriptor,
			const struct rwa_constant *vc, unsigned nv, const struct rwa_constant *fc, unsigned nf,
			struct rwa_render **render, struct rwa_render_info *info);""")
    sub_once(rh, """bool rwm_warm_take(const char *label, const struct rwa_render_shape *shape, struct rwa_render **render,
		   struct rwa_render_info *info);""", """bool rwm_warm_take(const char *label, const struct rwa_render_shape *shape, const struct rwa_constant *vc, unsigned nv,
		   const struct rwa_constant *fc, unsigned nf, struct rwa_render **render, struct rwa_render_info *info);""")

    rc = os.path.join(out, 'metal', 'recipes.cpp')
    sub_once(rc, """bool
recorded(const char *label)
{
	const size_t n = strlen(label);

	for (size_t i = 0; i < nrecipes; i++) {
		if (strncmp(recipes[i], label, n) == 0 && recipes[i][n] == ' ') {
			return true;
		}
	}
	return false;
}
""", """/* ios-sweet air21 (HakiOS-MTK a8ad3e2): a recipe's whole text (label, shape and constants) already among this
 * process's -- the same label is built with other constants too, and each is a pipeline of its own */
bool
recorded(const char *text)
{
	for (size_t i = 0; i < nrecipes; i++) {
		if (strcmp(recipes[i], text) == 0) {
			return true;
		}
	}
	return false;
}

/* the same constants, whatever their order (a recipe's from the file, against those the caller asks with) */
bool
same_constants(const struct rwa_constant *a, unsigned na, const struct rwa_constant *b, unsigned nb)
{
	na = na > 128 ? 128 : na;
	nb = nb > 128 ? 128 : nb;
	if (na != nb) {
		return false;
	}
	for (unsigned i = 0; i < na; i++) {
		bool found = false;

		for (unsigned k = 0; k < nb && !found; k++) {
			found = a[i].index == b[k].index && a[i].bits == b[k].bits;
		}
		if (!found) {
			return false;
		}
	}
	return true;
}
""")
    sub_once(rc, "\tunsigned nv, nf;\n\tstruct rwa_constant vc[32], fc[32];\n",
             "\tunsigned nv, nf;\n\tstruct rwa_constant vc[128], fc[128];   /* ios-sweet air21: 32 before (00e3adb) */\n")
    sub_once(rc, "\t\t\twhile (*at != '\\0' && *at != '|' && *at != '\\n' && *n < 32) {\n",
             "\t\t\twhile (*at != '\\0' && *at != '|' && *at != '\\n' && *n < 128) {\n")
    sub_once(rc, "\t\t\tfor (unsigned i = 0; whole && i < nv && i < 32; i++) {\n",
             "\t\t\tfor (unsigned i = 0; whole && i < nv && i < 128; i++) {\n")
    sub_once(rc, "\t\t\tfor (unsigned i = 0; whole && i < nf && i < 32; i++) {\n",
             "\t\t\tfor (unsigned i = 0; whole && i < nf && i < 128; i++) {\n")
    sub_once(rc, "\tpthread_mutex_lock(&compile_lock);\n\tif (!recorded(label)) {\n\t\ttext recipe;\n",
             "\tpthread_mutex_lock(&compile_lock);\n\t{\n\t\ttext recipe;\n")
    sub_once(rc, "\t\tif (whole && nrecipes == recipes_room) {\n",
             "\t\tif (whole && recorded(recipe.at)) {\n\t\t\twhole = false;\n\t\t}\n\t\tif (whole && nrecipes == recipes_room) {\n")
    sub_once(rc, "rwm_warm_load(const char *const *files, unsigned file_count)\n{\n\tchar line[2300];\n",
             "rwm_warm_load(const char *const *files, unsigned file_count)\n{\n\tchar line[8192];      /* ios-sweet air21: 2300, before 128 constants a stage */\n")
    sub_once(rc, """rwm_warm_take(const char *label, const struct rwa_render_shape *shape, struct rwa_render **render,
	      struct rwa_render_info *info)
{""", """rwm_warm_take(const char *label, const struct rwa_render_shape *shape, const struct rwa_constant *vc, unsigned nv,
	      const struct rwa_constant *fc, unsigned nf, struct rwa_render **render, struct rwa_render_info *info)
{""")
    sub_once(rc, "\t\tif (strcmp(w->label, label) != 0 || memcmp(&w->shape, shape, sizeof(*shape)) != 0) {\n",
             "\t\tif (strcmp(w->label, label) != 0 || memcmp(&w->shape, shape, sizeof(*shape)) != 0 ||\n"
             "\t\t    !same_constants(w->vc, w->nv, vc, nv) || !same_constants(w->fc, w->nf, fc, nf)) {\n")


def air18_mesa(tree):
    """air18 (2026-12-12): each colour attachment's own load action.
    air17 (air_fetch22, the forced-clear test): reds 191/223/239 inside one batch with nothing preloaded -- the fetch
    sees what earlier draws of its own pass wrote. With air16 (it sees the preloaded picture) the read works, so the
    fetch is not why the vibrant glyphs and the status bar fail. What air17's lines show instead: CoreAnimation's passes
    here have TWO colour attachments (both BGRA8, the second as large as the first: 828x1792 for the screen, 64x64 and
    128x64 for the glyph-sized ones), and its shaders read one and write the other (reads 0x2 writes 0x1, reads 0x1
    writes 0x2). Their pinned plug-in (render.cpp rwm_render_color) keeps only attachment 0's load action: a pass whose
    attachment 0 clears clears EVERY attachment with attachment 0's colour, and one whose attachment 0 loads loads every
    attachment -- the second attachment then starts with whatever the last pass left in it (Panfrost preloads it: the
    "preloaded 0x3" batches), where Metal starts it as the pass says (Clear, or DontCare). HakiOS-MTK's later driver
    keeps each attachment's own action (their rwa_draw.color_actions, November).
    Here: struct rwa_draw.sweet_clear_mask/sweet_clear (both copies), and rwa_render_draw clears each attachment the
    mask names to its own colour. The mask is made by the plug-in (air18_plugin) only for passes of more than one
    colour attachment; a pass of one is drawn exactly as before."""
    dst = os.path.join(tree, 'src', 'compiler', 'air')
    air18_draw_fields(os.path.join(dst, 'air_metal.h'))
    sub_once(os.path.join(dst, 'air_metal.c'), """      if (draw->clear_color)
         mask |= PIPE_CLEAR_COLOR;
""", """      if (draw->clear_color && !draw->sweet_clear_mask)
         mask |= PIPE_CLEAR_COLOR;
      /* ios-sweet air18: each colour attachment its own load action (Clear: its colour; DontCare: zero) */
      for (unsigned i = 0; draw->sweet_clear_mask && i < draw->color_count && i < 8; i++) {
         if (draw->sweet_clear_mask & (1u << i)) {
            union pipe_color_union one;

            for (unsigned c = 0; c < 4; c++)
               one.f[c] = draw->sweet_clear[i][c];
            pipe->clear(pipe, PIPE_CLEAR_COLOR0 << i, NULL, &one, 0.0, 0);
         }
      }
""")
    print("patch-air mesa: air18 in (each colour attachment's own load action)")


def air18_plugin(out):
    """air18, the plug-in's half (see air18_mesa): the pass keeps each colour attachment's load action and clear
    colour (render.cpp sweet_render_action, called beside rwm_render_color), the pass's first draw carries the mask
    (Clear: the attachment's own colour; DontCare: zero; Load: kept; attachment 0's DontCare stays a load, as before),
    and after it the attachments load, as the rest of the pass does already. air.args "air_actions=0": off (attachment
    0's action for all, as before).
    And "air18: pass ..." once per kind of pass (48): each colour attachment's format, size, load and store actions and
    storage mode."""
    air18_draw_fields(os.path.join(out, 'air_metal.h'))
    rh = os.path.join(out, 'metal', 'rwm.h')
    sub_once(rh, "\tbool complained;                /* one complaint an encoder about what it cannot do */\n};",
             "\tbool complained;                /* one complaint an encoder about what it cannot do */\n"
             "\tunsigned sweet_clear_mask;      /* ios-sweet air18: the colour attachments the first draw clears */\n"
             "\tfloat sweet_clear[8][4];\n};")
    sub_once(rh, "\tint base_vertex;\n\tunsigned instance_count, base_instance;\n};",
             "\tint base_vertex;\n\tunsigned instance_count, base_instance;\n"
             "\tunsigned sweet_clear_mask;      /* ios-sweet air18 */\n\tfloat sweet_clear[8][4];\n};")
    sub_once(rh, "void rwm_render_begin(struct rwm_render_state *state, struct rwa_device *device);\n",
             "void rwm_render_begin(struct rwm_render_state *state, struct rwa_device *device);\n"
             "/* ios-sweet air18: colour attachment `index`'s own MTLLoadAction and clear colour; and the pass, said once\n"
             " * per kind (n attachments, 7 values each: format, width, height, load, store, storage mode, index) */\n"
             "void sweet_render_action(struct rwm_render_state *state, unsigned index, unsigned long load,\n"
             "\t\t\t const double color[4]);\n"
             "void sweet_air18_pass(const unsigned long *values, unsigned n);\n")
    rc = os.path.join(out, 'metal', 'render.cpp')
    sub_once(rc, "\ts->clears = false;\n\ts->clears_depth = false;\n\ts->clears_stencil = false;\n}\n",
             "\ts->clears = false;\n\ts->clears_depth = false;\n\ts->clears_stencil = false;\n"
             "\ts->sweet_clear_mask = 0;       /* ios-sweet air18: after the first draw every attachment loads */\n}\n")
    sub_once(rc, "\tmemcpy(w->clear_color, s->clear_color, sizeof(w->clear_color));\n\td->clear_color = s->clears ? w->clear_color : nullptr;\n\td->depth = mesa_of(s->depth.core);\n",
             "\tmemcpy(w->clear_color, s->clear_color, sizeof(w->clear_color));\n\td->clear_color = s->clears ? w->clear_color : nullptr;\n"
             "\tif (s->color_count > 1 && s->sweet_clear_mask != 0) {   /* ios-sweet air18 */\n"
             "\t\td->sweet_clear_mask = s->sweet_clear_mask;\n"
             "\t\tmemcpy(d->sweet_clear, s->sweet_clear, sizeof(d->sweet_clear));\n\t}\n"
             "\td->depth = mesa_of(s->depth.core);\n")
    sub_once(rc, "extern \"C\" void\nrwm_render_begin(struct rwm_render_state *s, struct rwa_device *device)\n",
             r"""/* ios-sweet air18: each colour attachment's own load action (Metal: 0 DontCare, 1 Load, 2 Clear). Attachment 0
 * keeps the old rule (its Clear in s->clears; its DontCare loads); another attachment is cleared to its own colour
 * (Clear) or to zero (DontCare) and loaded only when it says Load. air.args "air_actions=0": off. */
extern "C" void
sweet_render_action(struct rwm_render_state *s, unsigned index, unsigned long load, const double color[4])
{
	static int on = -1;

	if (on < 0) {
		on = !rwm_boot_arg("air_actions=0");
		rwm_print("air18: each colour attachment's own load action %s\n", on ? "on" : "off (air_actions=0)");
	}
	if (!on || index >= 8) {
		return;
	}
	if (index == 0 ? load == 2 : load != 1) {
		for (unsigned c = 0; c < 4; c++) {
			s->sweet_clear[index][c] = load == 2 ? (float)color[c] : 0.0f;
		}
		s->sweet_clear_mask |= 1u << index;
	}
}

/* ios-sweet air18: the pass's colour attachments, once per kind */
extern "C" void
sweet_air18_pass(const unsigned long *v, unsigned n)
{
	static unsigned long long seen[48];
	static unsigned nseen;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	unsigned long long key = n;
	char line[400];
	int at;

	for (unsigned i = 0; i < n && i < 4; i++) {   /* format, size class, load, store, storage of each */
		key = key * 1000003ull + v[i * 7 + 0];
		key = key * 1000003ull + (v[i * 7 + 1] >= 700 ? 1 : v[i * 7 + 1] >= 200 ? 2 : 3);
		key = key * 31ull + v[i * 7 + 3] * 7 + v[i * 7 + 4] * 3 + v[i * 7 + 5];
	}
	pthread_mutex_lock(&lock);
	bool fresh = nseen < 48;
	for (unsigned k = 0; fresh && k < nseen; k++) {
		fresh = seen[k] != key;
	}
	if (fresh) {
		seen[nseen++] = key;
	}
	pthread_mutex_unlock(&lock);
	if (!fresh) {
		return;
	}
	at = snprintf(line, sizeof(line), "air18: pass with %u colour attachment(s):", n);
	for (unsigned i = 0; i < n && at > 0 && at < (int)sizeof(line); i++) {
		at += snprintf(line + at, sizeof(line) - at, " [%lu] fmt %lu %lux%lu load %lu store %lu storage %lu;",
			       v[i * 7 + 6], v[i * 7 + 0], v[i * 7 + 1], v[i * 7 + 2], v[i * 7 + 3], v[i * 7 + 4],
			       v[i * 7 + 5]);
	}
	rwm_print("%s\n", line);
}

extern "C" void
rwm_render_begin(struct rwm_render_state *s, struct rwa_device *device)
""")
    sub_once(rc, '#include "rwm.h"\n', '#include "rwm.h"\n#include <pthread.h>   /* ios-sweet air18 */\n#include <stdio.h>\n')
    sub_once(os.path.join(out, 'metal', 'draw.cpp'), '#include "rwm.h"\n',
             '#include "rwm.h"\n#include <string.h>   /* ios-sweet air18 */\n')
    sub_once(os.path.join(out, 'metal', 'draw.cpp'), "\tdraw.clear_color = d->clear_color;\n",
             "\tdraw.clear_color = d->clear_color;\n"
             "\tdraw.sweet_clear_mask = d->sweet_clear_mask;   /* ios-sweet air18 */\n"
             "\tmemcpy(draw.sweet_clear, d->sweet_clear, sizeof(draw.sweet_clear));\n")
    hm = os.path.join(out, 'hakiosmetal.m')
    sub_once(hm, """	/* what the pass draws into, whether it begins by clearing, and a resolve it cannot do (the core says why) */
	for (unsigned i = 0; i < 8; i++) {
		MTLRenderPassColorAttachmentDescriptor *attachment =
		    [[descriptor colorAttachments] objectAtIndexedSubscript:i];
		id texture = attachment != nil ? [attachment texture] : nil;
		MTLClearColor c;

		if (texture == nil) {
			continue;
		}
		c = [attachment clearColor];
		rwm_render_color(&_state, i, texture, rw_core_of(texture), [attachment loadAction] == MTLLoadActionClear,
				 (const double[4]){ c.red, c.green, c.blue, c.alpha }, [attachment storeAction],
				 [attachment resolveTexture] != nil);
	}
""", """	/* what the pass draws into, whether it begins by clearing, and a resolve it cannot do (the core says why) */
	unsigned long air18_values[8 * 7];
	unsigned air18_n = 0;
	for (unsigned i = 0; i < 8; i++) {
		MTLRenderPassColorAttachmentDescriptor *attachment =
		    [[descriptor colorAttachments] objectAtIndexedSubscript:i];
		id texture = attachment != nil ? [attachment texture] : nil;
		MTLClearColor c;

		if (texture == nil) {
			continue;
		}
		c = [attachment clearColor];
		rwm_render_color(&_state, i, texture, rw_core_of(texture), [attachment loadAction] == MTLLoadActionClear,
				 (const double[4]){ c.red, c.green, c.blue, c.alpha }, [attachment storeAction],
				 [attachment resolveTexture] != nil);
		/* ios-sweet air18: each attachment's own load action, and what the pass is made of */
		sweet_render_action(&_state, i, (unsigned long)[attachment loadAction],
				    (const double[4]){ c.red, c.green, c.blue, c.alpha });
		air18_values[air18_n * 7 + 0] = (unsigned long)[(id<MTLTexture>)texture pixelFormat];
		air18_values[air18_n * 7 + 1] = (unsigned long)[(id<MTLTexture>)texture width];
		air18_values[air18_n * 7 + 2] = (unsigned long)[(id<MTLTexture>)texture height];
		air18_values[air18_n * 7 + 3] = (unsigned long)[attachment loadAction];
		air18_values[air18_n * 7 + 4] = (unsigned long)[attachment storeAction];
		air18_values[air18_n * 7 + 5] = (unsigned long)[(id<MTLTexture>)texture storageMode];
		air18_values[air18_n * 7 + 6] = i;
		air18_n++;
	}
	sweet_air18_pass(air18_values, air18_n);
""")
    print("patch-air plugin: air18 in (each colour attachment's own load action, passes said once per kind)")


def air16_mesa_logs(tree):
    """air16 (2026-12-12): why the framebuffer fetch reads 0 here (rwm_xm_blend=0: the status bar's transparent part
    black; HakiOS-MTK's run 342). Mesa 25.0.7's Bifrost path, read: load_output -> load_rt_conversion_pan +
    load_converted_output_pan (bifrost_compile.c bi_lower_load_output) -> LD_TILE with the conversion descriptor from
    the RT_CONVERSION sysval (pan_cmdstream.c panfrost_upload_rt_conversion_sysval: the batch's cbuf format, or
    PIPE_FORMAT_NONE when the batch has no colour buffer at that index) and the shader's wait_6/wait_7 into the renderer
    state (pan_shader.h). Two bounded lines into sweetair.log, through sweet_air_line (sweet_air_say.c, same dylib):
    - "air16: rt conversion ..." for the first 32 uploads: rt, size, the batch's cbufs, the format, the value;
    - "air16: fragment shader with a fetch ..." for the first 32 such compiles: what it reads, fpk, wait_6/7, sysvals;
    - "air16: draw reading its targets ..." for the first 24 such draws: forward pixel kill, early-zs, blend masks."""
    cs = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_cmdstream.c')
    sub_once(cs, """   } else {
      pan_cast_and_pack(&uniform->u[0], INTERNAL_CONVERSION, cfg)
         cfg.memory_format =
            GENX(panfrost_format_from_pipe_format)(PIPE_FORMAT_NONE)->hw;
   }
}
#endif
""", """   } else {
      pan_cast_and_pack(&uniform->u[0], INTERNAL_CONVERSION, cfg)
         cfg.memory_format =
            GENX(panfrost_format_from_pipe_format)(PIPE_FORMAT_NONE)->hw;
   }
   {  /* ios-sweet air16/air17: what the tile read is told about the target, each combination once */
      extern void sweet_air_line(const char *text, size_t len);
      static uint64_t seen[48];
      static unsigned nseen;
      const bool has = rt < batch->key.nr_cbufs && batch->key.cbufs[rt];
      const uint64_t key = ((uint64_t)uniform->u[0] << 32) | (rt & 7) | ((size & 0x3f) << 3) |
                           ((batch->key.nr_cbufs & 0xf) << 9) |
                           ((has ? (unsigned)batch->key.cbufs[rt]->format : 0) & 0x3ff) << 13 |
                           (((unsigned)batch->key.width >> 4) & 0x1ff) << 23;
      bool fresh = nseen < 48;

      for (unsigned k = 0; fresh && k < nseen; k++)
         fresh = seen[k] != key;
      if (fresh) {
         seen[nseen++] = key;
         char line[220];
         int n = snprintf(line, sizeof(line),
                          "air17: rt conversion rt %u size %u: %u cbuf(s), cbuf %s, format %u (%ux%u) -> 0x%08x",
                          rt, size, batch->key.nr_cbufs, has ? "bound" : "NONE",
                          has ? (unsigned)batch->key.cbufs[rt]->format : 0,
                          has ? (unsigned)batch->key.width : 0, has ? (unsigned)batch->key.height : 0,
                          uniform->u[0]);
         if (n > 0)
            sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      }
   }
}
#endif
""")
    sub_once(cs, """         cfg.properties.allow_forward_pixel_to_kill =
            pan_allow_forward_pixel_to_kill(ctx, fs);
#else""", """         cfg.properties.allow_forward_pixel_to_kill =
            pan_allow_forward_pixel_to_kill(ctx, fs);
         if (fs->info.fs.outputs_read) {  /* ios-sweet air16/air17: a draw whose shader reads its targets */
            extern void sweet_air_line(const char *text, size_t len);
            extern const void *sweet_air17_fetch_batch;
            static uint64_t seen[48];
            static unsigned nseen;
            const struct pipe_framebuffer_state *pfb = &ctx->pipe_framebuffer;
            const unsigned f0 = pfb->nr_cbufs > 0 && pfb->cbufs[0] ? (unsigned)pfb->cbufs[0]->format : 0;
            const unsigned f1 = pfb->nr_cbufs > 1 && pfb->cbufs[1] ? (unsigned)pfb->cbufs[1]->format : 0;
            const uint64_t key = (uint64_t)(fs->info.fs.outputs_read & 0xff) |
                                 (uint64_t)(cfg.properties.allow_forward_pixel_to_kill ? 1 : 0) << 8 |
                                 (uint64_t)(earlyzs.kill & 3) << 9 | (uint64_t)(earlyzs.update & 3) << 11 |
                                 (uint64_t)(ctx->blend->enabled_mask & 0xff) << 13 |
                                 (uint64_t)(ctx->blend->load_dest_mask & 0xff) << 21 | (uint64_t)(rt_count & 0xf) << 29 |
                                 (uint64_t)(f0 & 0x3ff) << 33 | (uint64_t)(f1 & 0x3ff) << 43 |
                                 (uint64_t)(fs->info.fs.outputs_written & 0xff) << 53;
            bool fresh = nseen < 48;

            sweet_air17_fetch_batch = ctx->batch;
            for (unsigned k = 0; fresh && k < nseen; k++)
               fresh = seen[k] != key;
            if (fresh) {
               seen[nseen++] = key;
               char line[220];
               int n = snprintf(line, sizeof(line),
                                "air17: draw reading its targets 0x%x (writes 0x%x): fpk %d, kill %d update %d, "
                                "blend on 0x%x reads dest 0x%x, %u cbuf(s) formats %u/%u",
                                (unsigned)fs->info.fs.outputs_read, (unsigned)fs->info.fs.outputs_written,
                                (int)cfg.properties.allow_forward_pixel_to_kill,
                                (int)earlyzs.kill, (int)earlyzs.update, (unsigned)ctx->blend->enabled_mask,
                                (unsigned)ctx->blend->load_dest_mask, rt_count, f0, f1);
               if (n > 0)
                  sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
            }
         }
#else""")
    air17_mesa_batches(tree)
    sh = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_shader.c')
    sub_once(sh, "   screen->vtbl.compile_shader(s, &inputs, &out->binary, &out->info);\n",
             """   screen->vtbl.compile_shader(s, &inputs, &out->binary, &out->info);
   {  /* ios-sweet air16: a fragment shader that reads its targets, as compiled */
      extern void sweet_air_line(const char *text, size_t len);
      static unsigned said;

      if (s->info.stage == MESA_SHADER_FRAGMENT && (s->info.fs.uses_fbfetch_output || out->info.fs.outputs_read) &&
          said++ < 12) {
         char line[240];
         int n = snprintf(line, sizeof(line),
                          "air16: fragment shader with a fetch: reads targets 0x%x (writes 0x%x), fbfetch %d, fpk %d, "
                          "wait_6 %d wait_7 %d, %u sysval(s), %u work registers, %u bytes",
                          (unsigned)out->info.fs.outputs_read, (unsigned)out->info.fs.outputs_written,
                          (int)s->info.fs.uses_fbfetch_output, (int)out->info.fs.can_fpk,
                          (int)out->info.bifrost.wait_6, (int)out->info.bifrost.wait_7,
                          (unsigned)out->sysvals.sysval_count, (unsigned)out->info.work_reg_count,
                          (unsigned)out->binary.size);
         if (n > 0)
            sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      }
   }
""")
    sub_once(sh, '#include "pan_context.h"\n', '#include "pan_context.h"\n#include <stdio.h>   /* ios-sweet air16 */\n')
    print("patch-air mesa: air16/air17 logs in (rt conversion, fetch shaders, draws and batches that read their targets), air_forceclear")


def air15_mesa_fixes(tree, a, air):
    """air15 (2026-12-12): fixes HakiOS-MTK made after our pin (fa0e15f), taken from db32d08 (MIT), all three on the
    Mali-G52 r1 and Mesa 25.0.7's panfrost, the path we run:
    1. tools/air/mesa-fixes/panfrost-v7-swz-h8.patch (bi_lower_swizzle.c): a halfword swizzle of an 8-bit
       instruction's source has no SWZ.v4i8 encoding -- on a build without assertions "~0 shifted into the
       instruction's other fields", wrong code and no fault. SWZ.v2i16 makes the same bytes.
    2. tools/air/mesa-fixes/panfrost-v7-b8csel.patch (bifrost_compile.c, their 49da41f, run 230: 0 of 634 chains
       failed against 67 of 280): a b8csel of 16/32-bit values is emitted as MUX.v4i8 + SWZ.v4i8, a reserved
       encoding (status 0x51); made a csel of the values' width with the condition widened.
    3. air_metal.c bind_stage (their 77b07a2, runs 333/334: 0 of 10556 and 0 of 2592 chains failed): a sampler in
       every slot the shader declares one at, not only where a texture went -- panfrost writes an empty slot as 32
       zero bytes, which the Mali refuses (0x58) or reads as garbage when the shader samples through it."""
    fixes = os.path.join(air, 'mesa-fixes')
    for name in ('panfrost-v7-swz-h8.patch', 'panfrost-v7-b8csel.patch'):
        run_patch(tree, rd(os.path.join(fixes, name)), name)
    sub_once(a, "   unsigned num_views = 0, num_images = 0, num_samplers = 0;\n",
             "   unsigned num_views = 0, num_images = 0, num_samplers = 0;\n"
             "   unsigned declared_samplers = 0;   /* ios-sweet air15 (HakiOS-MTK 77b07a2) */\n")
    sub_once(a, "      case AIR_RESOURCE_SAMPLER:\n         if (r->inline_sampler) {\n",
             "      case AIR_RESOURCE_SAMPLER:\n"
             "         declared_samplers = MAX2(declared_samplers, r->index + 1);   /* ios-sweet air15 */\n"
             "         if (r->inline_sampler) {\n")
    sub_once(a, "   for (unsigned i = 0; i < num_views; i++) {\n      if (!views[i] || samplers[i])\n         continue;\n",
             "   /* ios-sweet air15 (HakiOS-MTK 77b07a2): and in every slot the shader declares a sampler at that nothing\n"
             "    * was bound to, and every gap below the last one -- Metal numbers samplers apart from textures, and\n"
             "    * panfrost writes an empty slot as a descriptor of zeros */\n"
             "   const unsigned sampler_slots = MAX3(num_views, num_samplers, declared_samplers);\n"
             "   for (unsigned i = 0; i < sampler_slots && i < ARRAY_SIZE(samplers); i++) {\n"
             "      if (samplers[i] || (i < num_views && !views[i] && i >= declared_samplers && i >= num_samplers))\n"
             "         continue;\n")
    # 4. the framebuffer fetch test (their rwa_tint=4, 15 November), off unless /var/sweet/air.args says
    #    "air_fetchtest=1": colour 0 of every fragment shader becomes half of what the target holds under the pixel,
    #    read through the fetch, plus half red. Where the read works, layers over layers grow redder (0.5, 0.75,
    #    0.875...); where it reads 0, everything drawn is the same flat 0.5 red.
    n2 = os.path.join(os.path.dirname(a), 'air_to_nir.c')
    sub_once(n2, "/* A value into an output whose variable may be wider than the value (a widened varying). */\n"
                 "static void\nstore_output(struct air_ctx *c, nir_variable *var, nir_def *v)\n{\n",
             r"""/* ios-sweet air15: /var/sweet/air.args "air_fetchtest=1" (see store_output) */
static int
sweet_air_fetchtest(void)
{
   static int on = -1;

   if (on < 0) {
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);

         text[n] = '\0';
         fclose(f);
      }
      on = strstr(text, "air_fetchtest=1") != NULL;
   }
   return on;
}

/* A value into an output whose variable may be wider than the value (a widened varying). */
static void
store_output(struct air_ctx *c, nir_variable *var, nir_def *v)
{
   /* ios-sweet air15 (HakiOS-MTK's rwa_tint=4): colour 0 = 0.5 * what the target holds + (0.5, 0, 0, 0.5) */
   if (sweet_air_fetchtest() && c->nir->info.stage == MESA_SHADER_FRAGMENT &&
       var->data.location == FRAG_RESULT_DATA0 && v->num_components == 4 &&
       glsl_get_base_type(glsl_without_array(var->type)) != GLSL_TYPE_UINT &&
       glsl_get_base_type(glsl_without_array(var->type)) != GLSL_TYPE_INT) {
      nir_io_semantics sem = {
         .location = FRAG_RESULT_DATA0,
         .num_slots = 1,
         .fb_fetch_output = true,
         .fb_fetch_output_coherent = true,
      };
      nir_def *dst = nir_load_output(&c->b, 4, 32, nir_imm_int(&c->b, 0), .dest_type = nir_type_float32,
                                     .io_semantics = sem);
      nir_def *t = nir_fadd(&c->b, nir_fmul_imm(&c->b, dst, 0.5), nir_imm_vec4(&c->b, 0.5, 0.0, 0.0, 0.5));

      v = v->bit_size == 16 ? nir_f2f16(&c->b, t) : t;
      c->nir->info.outputs_read |= BITFIELD64_BIT(FRAG_RESULT_DATA0);
      c->nir->info.fs.uses_fbfetch_output = true;
      c->nir->info.fs.fbfetch_coherent = true;
      c->info->fbfetch_targets |= 1u;
   }
""")
    print("patch-air mesa: air15 fixes in (swz-h8, b8csel, a sampler in every declared slot, air_fetchtest)")
    air16_mesa_logs(tree)
    air18_mesa(tree)
    air19_mesa(tree)
    air20_mesa(tree)
    air21_mesa(tree)
    air22_mesa(tree)
    air23_mesa(tree)
    air24_mesa(tree)
    air26_mesa(tree)
    air32_mesa(tree)
    air34_mesa(tree)
    # air25: HakiOS-MTK a135b47 (MIT), rebased on this tree -- what the static initializer wrote is known while
    # translating, so the uber-shader's colour opcodes are constants (compile time of its pipelines)
    run_patch(tree, rd(os.path.join(air, 'mesa-fixes', 'air25-static-init-fold.patch')), 'air25-static-init-fold.patch')


def air32_mesa(tree):
    """air32 (2026-12-18): the AIR -> NIR translations kept on disk between boots (tools/air/sweet_air_cache.c). In
    rwa_render_create each stage's key (this library's UUID, the stage, the entry, the module, the constants handed
    over, /var/sweet/air.args) is looked up first; only without a record the module is translated as before, and what
    air_to_nir gave back is stored before anything changes it. air_fetch45: 10.8 s of the warm-up's 14.3 s were the
    translation. The "!rwm pipelines" line says the cache's counts. air.args air_cache=0: off; air_cache=2: refill."""
    am = os.path.join(tree, 'src/compiler/air/air_metal.c')
    sub_once(am, '#include "nir_air.h"\n',
             '#include "nir_air.h"\n#include "sweet_air_cache.h"     /* ios-sweet air32: translations kept on disk */\n')
    sub_once(am, """   struct air_constant_value *ffc;
   unsigned num_ffc =
      air_module_function_constants(render->mem_ctx, fragment_bitcode, fragment_size, &ffc);
   take_constants(ffc, num_ffc, next_fragment_constants, next_fragment_count);
   next_fragment_count = 0;
   const struct air_to_nir_options fopts = { .constants = ffc, .num_constants = num_ffc };
   const char *error;
   nir_shader *fs = air_to_nir(render->mem_ctx, fragment_bitcode, fragment_size,
                               fragment_entry, &fopts, device->nir_options, &render->finfo,
                               &error);
""", """   /* ios-sweet air32 (tools/air/sweet_air_cache.c): the translation this library made of the same module, entry and
    * constants in an earlier boot, from /var/tmp/aircache; without one, translated as before and kept */
   struct sweet_air_cache_key fkey;
   sweet_air_cache_key(&fkey, 'F', fragment_bitcode, fragment_size, fragment_entry, next_fragment_constants,
                       next_fragment_count);
   const char *error = NULL;
   nir_shader *fs = sweet_air_cache_get(&fkey, render->mem_ctx, device->nir_options, &render->finfo);
   if (fs) {
      next_fragment_count = 0;
   } else {
   struct air_constant_value *ffc;
   unsigned num_ffc =
      air_module_function_constants(render->mem_ctx, fragment_bitcode, fragment_size, &ffc);
   take_constants(ffc, num_ffc, next_fragment_constants, next_fragment_count);
   next_fragment_count = 0;
   const struct air_to_nir_options fopts = { .constants = ffc, .num_constants = num_ffc };
   fs = air_to_nir(render->mem_ctx, fragment_bitcode, fragment_size,
                   fragment_entry, &fopts, device->nir_options, &render->finfo,
                   &error);
   if (fs)
      sweet_air_cache_put(&fkey, fs, &render->finfo);
   }
""")
    sub_once(am, """      struct air_constant_value *vfc;
      unsigned num_vfc =
         air_module_function_constants(render->mem_ctx, vertex_bitcode, vertex_size, &vfc);
      take_constants(vfc, num_vfc, next_vertex_constants, next_vertex_count);
      const struct air_to_nir_options vopts = { .constants = vfc, .num_constants = num_vfc };
      vs = air_to_nir(render->mem_ctx, vertex_bitcode, vertex_size, vertex_entry, &vopts,
                      device->nir_options, &render->vinfo, &error);
""", """      /* ios-sweet air32: as the fragment stage above */
      struct sweet_air_cache_key vkey;
      sweet_air_cache_key(&vkey, 'V', vertex_bitcode, vertex_size, vertex_entry, next_vertex_constants,
                          next_vertex_count);
      vs = sweet_air_cache_get(&vkey, render->mem_ctx, device->nir_options, &render->vinfo);
      if (!vs) {
      struct air_constant_value *vfc;
      unsigned num_vfc =
         air_module_function_constants(render->mem_ctx, vertex_bitcode, vertex_size, &vfc);
      take_constants(vfc, num_vfc, next_vertex_constants, next_vertex_count);
      const struct air_to_nir_options vopts = { .constants = vfc, .num_constants = num_vfc };
      vs = air_to_nir(render->mem_ctx, vertex_bitcode, vertex_size, vertex_entry, &vopts,
                      device->nir_options, &render->vinfo, &error);
      if (vs)
         sweet_air_cache_put(&vkey, vs, &render->vinfo);
      }
""")
    sub_once(am, """      char line[200];

      if (rwa_pipelines_made) {
         snprintf(line, sizeof(line), "!rwm pipelines: %llu made, %llu ms translating, %llu ms compiling",
                  (unsigned long long)rwa_pipelines_made, (unsigned long long)(rwa_pipelines_translate_ns / 1000000),
                  (unsigned long long)(rwa_pipelines_compile_ns / 1000000));
""", """      char line[640];   /* ios-sweet air34: room for both caches' counts */

      if (rwa_pipelines_made) {
         snprintf(line, sizeof(line), "!rwm pipelines: %llu made, %llu ms translating, %llu ms compiling",
                  (unsigned long long)rwa_pipelines_made, (unsigned long long)(rwa_pipelines_translate_ns / 1000000),
                  (unsigned long long)(rwa_pipelines_compile_ns / 1000000));
         {  /* ios-sweet air32: what the disk cache did */
            size_t used = strlen(line);
            sweet_air_cache_said(line + used, sizeof(line) - used);
         }
""")
    print("patch-air mesa: air32 in (AIR -> NIR translations kept on disk, /var/tmp/aircache; air_cache=0 off)")


def air34_mesa(tree):
    """air34 (2026-12-19): panfrost's compiled variants kept on disk beside air32's translations. Round 51 with the
    translations read back: warm-up 3.0 s, of it "416 shader variants compiled in 1978 ms". Mesa's own answer is
    pan_disk_cache.c (key: the shader's NIR SHA-1 + the variant key; value: the binary, pan_shader_info, sysvals), which
    does nothing in this build (-Dshader-cache=disabled; its identity is an ELF build-id a Mach-O image has not). Its two
    calls are given our store instead (sweet_air_blob_* in tools/air/sweet_air_cache.c): the same key and value as
    upstream's, records checked by SHA-1 when read. air.args air_pcache=0: off (air_cache=0 turns off both halves)."""
    pc = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_disk_cache.c')
    # upstream's two functions renamed out of the way; ours, with their names, at the end of the file
    sub_once(pc, '#include "pan_context.h"\n', """#include "pan_context.h"

#ifdef SWEET_IOS
/* ios-sweet air34 (tools/air/patch-air.py): the store and the lookup below are this file's own at its end */
#define panfrost_disk_cache_store panfrost_disk_cache_store_upstream
#define panfrost_disk_cache_retrieve panfrost_disk_cache_retrieve_upstream
/* (prototypes of the renamed ones: -Werror=missing-prototypes) */
void panfrost_disk_cache_store(struct disk_cache *cache, const struct panfrost_uncompiled_shader *uncompiled,
                               const struct panfrost_shader_key *key, const struct panfrost_shader_binary *binary);
bool panfrost_disk_cache_retrieve(struct disk_cache *cache, const struct panfrost_uncompiled_shader *uncompiled,
                                  const struct panfrost_shader_key *key, struct panfrost_shader_binary *binary);
#endif
""")
    wr(pc, rd(pc) + r"""
#ifdef SWEET_IOS
#undef panfrost_disk_cache_store
#undef panfrost_disk_cache_retrieve
#include <stdlib.h>

/* ios-sweet air34: tools/air/sweet_air_cache.c (in the same image, libsweet-air.dylib) */
bool sweet_air_blob_key(unsigned char out[20], const char *kind, const void *data, size_t size);
void *sweet_air_blob_get(const unsigned char key[20], const char *kind, size_t *size);
void sweet_air_blob_put(const unsigned char key[20], const char *kind, const void *data, size_t size);
void sweet_air_blob_bad(const unsigned char key[20], const char *kind, const char *why);

#define SWEET_PAN_KIND "pan"
#define SWEET_PAN_FORMAT 1u

/* upstream's key (panfrost_disk_cache_compute_key): the NIR's SHA-1 and the variant key; sweet_air_blob_key adds the
 * library, air.args and the boot arguments */
static bool
sweet_pan_key(const struct panfrost_uncompiled_shader *uncompiled, const struct panfrost_shader_key *key,
              unsigned char out[20])
{
   uint8_t data[sizeof(uncompiled->nir_sha1) + sizeof(*key)];

   memcpy(data, uncompiled->nir_sha1, sizeof(uncompiled->nir_sha1));
   memcpy(data + sizeof(uncompiled->nir_sha1), key, sizeof(*key));
   return sweet_air_blob_key(out, SWEET_PAN_KIND, data, sizeof(data));
}

void
panfrost_disk_cache_store(struct disk_cache *cache, const struct panfrost_uncompiled_shader *uncompiled,
                          const struct panfrost_shader_key *key, const struct panfrost_shader_binary *binary)
{
   unsigned char k[20];

   (void)cache;
   if (binary == NULL || binary->binary.size == 0 || !sweet_pan_key(uncompiled, key, k))
      return;

   /* upstream's blob, with the sizes of the two structs in front so a build that lays them out otherwise misses */
   struct blob blob;
   blob_init(&blob);
   blob_write_uint32(&blob, SWEET_PAN_FORMAT);
   blob_write_uint32(&blob, (uint32_t)sizeof(binary->info));
   blob_write_uint32(&blob, (uint32_t)sizeof(binary->sysvals));
   blob_write_uint32(&blob, binary->binary.size);
   blob_write_bytes(&blob, binary->binary.data, binary->binary.size);
   blob_write_bytes(&blob, &binary->info, sizeof(binary->info));
   blob_write_bytes(&blob, &binary->sysvals, sizeof(binary->sysvals));
   if (!blob.out_of_memory)
      sweet_air_blob_put(k, SWEET_PAN_KIND, blob.data, blob.size);
   blob_finish(&blob);
}

bool
panfrost_disk_cache_retrieve(struct disk_cache *cache, const struct panfrost_uncompiled_shader *uncompiled,
                             const struct panfrost_shader_key *key, struct panfrost_shader_binary *binary)
{
   unsigned char k[20];
   size_t size = 0;

   (void)cache;
   if (!sweet_pan_key(uncompiled, key, k))
      return false;
   void *buffer = sweet_air_blob_get(k, SWEET_PAN_KIND, &size);
   if (buffer == NULL)
      return false;

   struct blob_reader r;
   blob_reader_init(&r, buffer, size);
   uint32_t format = blob_read_uint32(&r);
   uint32_t info_size = blob_read_uint32(&r);
   uint32_t sysvals_size = blob_read_uint32(&r);
   uint32_t binary_size = blob_read_uint32(&r);
   if (r.overrun || format != SWEET_PAN_FORMAT || info_size != sizeof(binary->info) ||
       sysvals_size != sizeof(binary->sysvals) || binary_size == 0 || binary_size > size) {
      free(buffer);
      sweet_air_blob_bad(k, SWEET_PAN_KIND, "another layout");
      return false;
   }

   util_dynarray_init(&binary->binary, NULL);
   void *ptr = util_dynarray_resize_bytes(&binary->binary, binary_size, 1);
   if (ptr == NULL) {
      free(buffer);
      util_dynarray_fini(&binary->binary);
      return false;
   }
   blob_copy_bytes(&r, ptr, binary_size);
   blob_copy_bytes(&r, &binary->info, sizeof(binary->info));
   blob_copy_bytes(&r, &binary->sysvals, sizeof(binary->sysvals));
   bool whole = !r.overrun && r.current == r.end;
   free(buffer);
   if (!whole) {
      util_dynarray_fini(&binary->binary);
      memset(&binary->info, 0, sizeof(binary->info));
      memset(&binary->sysvals, 0, sizeof(binary->sysvals));
      sweet_air_blob_bad(k, SWEET_PAN_KIND, "its length");
      return false;
   }
   return true;
}
#endif
""")
    print("patch-air mesa: air34 in (panfrost's compiled variants kept on disk with air32's records; air_pcache=0 off)")


def air26_mesa(tree):
    """air26 (2026-12-15): where the GPU's time goes. air.args "air_passtime=1": every pass is waited for when it is sent
    off (at a change of target, and at the command buffer's end), so flush-to-fence is that pass alone; added up by
    target size, format and first pipeline label, the 12 costliest told every 10 s ("air26" lines). It serialises the
    GPU and the processor: frames are slower while it is on. Draws only (no compute, no blits)."""
    am = os.path.join(tree, 'src/compiler/air/air_metal.c')
    sub_once(am, "static uint64_t\nsweet_flush_seq(struct rwa_device *device)\n{\n",
             r"""/* ios-sweet air26: the pass being recorded, and the cost of each kind of pass so far */
static struct { unsigned w, h, fmt, draws; char label[64]; } sweet_pass;
static struct { unsigned w, h, fmt; char label[64]; uint64_t n, ns, max_ns, draws; } sweet_cost[96];

static int
sweet_passtime_on(void)
{
   static int on = -1;

   if (on < 0) {
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         size_t n = fread(text, 1, sizeof(text) - 1, f);

         text[n] = '\0';
         fclose(f);
      }
      on = strstr(text, "air_passtime=1") != NULL;
      /* air36: or the abtest token "passtime" (SweetMTLDriver puts the phase's name in SWEET_AB_PHASE), so one phase of
       * a round measures and the others run as usual */
      if (!on && getenv("SWEET_AB_PHASE") != NULL && strstr(getenv("SWEET_AB_PHASE"), "passtime") != NULL)
         on = 1;
   }
   return on;
}

/* send off the pass in flight and wait for it; in place of a plain flush */
static void
sweet_pass_timed(struct rwa_device *device, struct pipe_context *pipe, struct pipe_screen *screen)
{
   extern void sweet_air_line(const char *text, size_t len);
   static uint64_t told_at, others;
   struct pipe_fence_handle *fence = NULL;
   const uint64_t from = os_time_get_nano();
   uint64_t took, now;
   unsigned i;

   (void)device;
   pipe->flush(pipe, &fence, 0);
   if (fence) {
      screen->fence_finish(screen, NULL, fence, OS_TIMEOUT_INFINITE);
      screen->fence_reference(screen, &fence, NULL);
   }
   now = os_time_get_nano();
   took = now - from;
   if (!sweet_pass.draws)
      return;
   for (i = 0; i < ARRAY_SIZE(sweet_cost); i++) {
      if (!sweet_cost[i].n) {
         sweet_cost[i].w = sweet_pass.w;
         sweet_cost[i].h = sweet_pass.h;
         sweet_cost[i].fmt = sweet_pass.fmt;
         memcpy(sweet_cost[i].label, sweet_pass.label, sizeof(sweet_pass.label));
      }
      if (sweet_cost[i].w == sweet_pass.w && sweet_cost[i].h == sweet_pass.h && sweet_cost[i].fmt == sweet_pass.fmt &&
          !strcmp(sweet_cost[i].label, sweet_pass.label))
         break;
   }
   if (i < ARRAY_SIZE(sweet_cost)) {
      sweet_cost[i].n++;
      sweet_cost[i].ns += took;
      sweet_cost[i].draws += sweet_pass.draws;
      sweet_cost[i].max_ns = MAX2(sweet_cost[i].max_ns, took);
   } else {
      others++;
   }
   sweet_pass.draws = 0;
   if (!told_at)
      told_at = now;
   if (now - told_at < 10000000000ull)
      return;
   for (unsigned top = 0; top < 12; top++) {
      unsigned best = 0;
      char line[260];

      for (i = 1; i < ARRAY_SIZE(sweet_cost); i++)
         if (sweet_cost[i].ns > sweet_cost[best].ns)
            best = i;
      if (!sweet_cost[best].ns)
         break;
      int n = snprintf(line, sizeof(line),
                       "air26: #%u %ux%u fmt %u %s: %llu passes, %.1f ms in all, %.2f ms each, max %.2f, %llu draws",
                       top + 1, sweet_cost[best].w, sweet_cost[best].h, sweet_cost[best].fmt, sweet_cost[best].label,
                       (unsigned long long)sweet_cost[best].n, sweet_cost[best].ns / 1e6,
                       sweet_cost[best].ns / 1e6 / sweet_cost[best].n, sweet_cost[best].max_ns / 1e6,
                       (unsigned long long)sweet_cost[best].draws);
      if (n > 0)
         sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
      sweet_cost[best].ns = 0;
   }
   if (others) {
      static const char full[] = "air26: more kinds of pass than the table holds, the rest not counted";
      sweet_air_line(full, sizeof(full) - 1);
      others = 0;
   }
   memset(sweet_cost, 0, sizeof(sweet_cost));
   told_at = now;
}

static uint64_t
sweet_flush_seq(struct rwa_device *device)
{
""")
    sub_once(am, "   if (!sweet_seq_on())\n      return 0;\n   device->pipe->flush(device->pipe, &fence, 0);\n",
             "   if (!sweet_seq_on())\n      return 0;\n"
             "   if (sweet_passtime_on())   /* ios-sweet air26 */\n"
             "      sweet_pass_timed(device, device->pipe, device->screen);\n"
             "   device->pipe->flush(device->pipe, &fence, 0);\n")
    sub_once(am, "         if (last_cbuf || last_zs)\n            pipe->flush(pipe, NULL, 0);\n",
             """         if (last_cbuf || last_zs) {
#ifdef SWEET_IOS
            if (sweet_passtime_on())   /* ios-sweet air26 */
               sweet_pass_timed(NULL, pipe, pipe->screen);
            else
#endif
               pipe->flush(pipe, NULL, 0);
         }
""")
    sub_once(am, "      sweet_air19_current_label = render->sweet_label[0] ? render->sweet_label : NULL;   /* ios-sweet air19 */\n",
             "      sweet_air19_current_label = render->sweet_label[0] ? render->sweet_label : NULL;   /* ios-sweet air19 */\n"
             """#ifdef SWEET_IOS
      if (sweet_passtime_on() && !sweet_pass.draws++) {   /* ios-sweet air26: the pass's first draw names it */
         sweet_pass.w = fb.width;
         sweet_pass.h = fb.height;
         sweet_pass.fmt = fb.nr_cbufs && fb.cbufs[0] ? (unsigned)fb.cbufs[0]->format : 0;
         snprintf(sweet_pass.label, sizeof(sweet_pass.label), "%s", render->sweet_label);
      }
#endif
""")
    print("patch-air mesa: air26 in (air_passtime: GPU time by kind of pass)")


def mesa(tree, hk, air):
    hk_mesa = os.path.join(hk, 'tools', 'mesa')

    # 1. the AIR frontend (their tools/mesa/air) as src/compiler/air, and the one meson line that reaches it
    dst = os.path.join(tree, 'src', 'compiler', 'air')
    shutil.rmtree(dst, ignore_errors=True)
    shutil.copytree(os.path.join(hk_mesa, 'air'), dst)
    for f in ('sweet_air_glue.h', 'sweet_air_say.c', 'sweet_air_mesa.c', 'sweet_air_cache.c', 'sweet_air_cache.h',
              'sweet_air_grain.c', 'sweet_air_grain.h', 'sweet_air_keep.h'):
        shutil.copy(os.path.join(air, f), os.path.join(dst, f))
    run_patch(tree, rd(os.path.join(hk_mesa, 'air-frontend.patch')), 'air-frontend.patch')

    # 2. their panfrost changes for Metal's shaders (panfrost-hakios-perf.patch): every UBO pushed, 16-bit UBO loads
    #    widened to words, small private arrays in registers instead of scratch memory, transaction elimination off
    #    (IOSurfaces change behind a resource), variant compiles counted. Its pan_job.c hunk extends their Darwin patch,
    #    which we do not take (ours is tools/mesa-ios/patch-mesa.py): the counters it would define are in sweet_air_mesa.c.
    perf = without_files(rd(os.path.join(hk_mesa, 'panfrost-hakios-perf.patch')),
                         {'src/gallium/drivers/panfrost/pan_job.c'})
    run_patch(tree, perf, 'panfrost-hakios-perf.patch (without pan_job.c)')

    # 3. libOSMesa carries the frontend and air_metal.c (their panfrost-osmesa-air.patch, written again for our
    #    meson.build). The image is installed as /usr/local/lib/libsweet-air.dylib, next to the OpenGL one.
    m = os.path.join(tree, 'src', 'gallium', 'targets', 'osmesa', 'meson.build')
    sub_once(m, "  'osmesa_target.c',\n  gnu_symbol_visibility : 'hidden',\n",
             "  ['osmesa_target.c', '../../../compiler/air/air_metal.c', '../../../compiler/air/sweet_air_mesa.c',\n"
             "   '../../../compiler/air/sweet_air_say.c', '../../../compiler/air/sweet_air_cache.c',\n"
             "   '../../../compiler/air/sweet_air_grain.c'],\n"
             "  gnu_symbol_visibility : 'hidden',\n")
    # (their kernel's job-queue calls are weak: absent here, so a command buffer waits for its fence instead)
    sub_once(m, "  link_args : [ld_args_gc_sections, osmesa_link_args],\n",
             "  link_args : [ld_args_gc_sections, osmesa_link_args, '-Wl,-U,_hakios_drm_last_seq',\n"
             "               '-Wl,-U,_hakios_drm_wait_seq', '-Wl,-U,_hakios_drm_surface_seq'],\n")
    sub_once(m, "    inc_gallium_drivers,\n  ],\n",
             "    inc_gallium_drivers, inc_mapi, inc_mesa, inc_gallium_winsys_sw,\n  ],\n")
    sub_once(m, "driver_swrast, driver_panfrost, dep_libdrm, idep_mesautil,\n",
             "driver_swrast, driver_panfrost, dep_libdrm, idep_mesautil, idep_air,\n")

    # 4. air_metal.c on our kernel
    a = os.path.join(dst, 'air_metal.c')
    sub_once(a, "#include <stdarg.h>\n#include <stddef.h>\n",
             """/* ios-sweet (tools/air/patch-air.py): logs and switches (sweet_air_glue.h), the screen and the surface import */
#include <stdint.h>
#include "sweet_air_glue.h"
struct pipe_screen;
struct pipe_screen *sweet_panfrost_screen(void);
int sweet_air_surface_fd(uint32_t surface, uint64_t *size_out);
void sweet_drm_forget_fd(int fd);

#include <stdarg.h>
#include <stddef.h>
""")
    # the screen: panfrost on the SweetMali service, as libOSMesa opens it (tools/mesa-ios/osmesa/sweet_winsys.c)
    s = rd(a)
    begin = s.find("   if (!software) {\n      int fd = drmOpenWithType(\"panfrost\", NULL, DRM_NODE_RENDER);\n")
    end_mark = "      device->screen = panfrost_drm_screen_create(fd, &config);\n"
    end = s.find(end_mark, begin)
    if begin < 0 or end < 0 or s.count(end_mark) != 1:
        sys.exit("patch-air: air_metal.c: the panfrost screen block was not found as expected")
    s = s[:begin] + ("   if (!software) {\n"
                     "      /* ios-sweet: panfrost on the SweetMali service (sweet_panfrost_screen, libOSMesa's own) */\n"
                     "      device->screen = sweet_panfrost_screen();\n") + s[end + len(end_mark):]
    wr(a, s)
    # the import: the surface's pages through the shim's IMPORT_HOST, not an ID their kernel looks up
    sub_once(a, "      texture->res = device->screen->resource_from_handle(device->screen, &templ, &whandle,\n"
                "                                                          PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE);\n",
             """#ifdef SWEET_IOS
      /* ios-sweet: the surface's own pages (SweetMali IMPORT_HOST), cleaned once (sweet_air_mesa.c) */
      int sweet_fd = sweet_air_surface_fd((uint32_t)import->id, &whandle.size);
      if (sweet_fd < 0) {
         say(why, why_size, "IOSurface %d: its pages were not given to the GPU (no such surface, a base address "
                            "not on a 16 KB page, or the kernel refused the import)", import->id);
         free(texture);
         return NULL;
      }
      whandle.handle = (unsigned)sweet_fd;
#endif
      texture->res = device->screen->resource_from_handle(device->screen, &templ, &whandle,
                                                          PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE);
#ifdef SWEET_IOS
      sweet_drm_forget_fd(sweet_fd);
#endif
""")

    # air2: command buffers sent off and not waited for. rwm_submit (their command.cpp) waits for the GPU at every commit
    # unless rwa_flush_seq gives a job number -- their kernel's (hakios_drm_last_seq), absent here, so in air1 every
    # command buffer of the window server waited ~10 ms for its own frame ("gpu wait 9.4-12.2 ms/cb", fetch air_fetch1).
    # Here the numbers are Gallium's fences, kept in a ring: the window server goes on to its next frame while the GPU
    # draws this one; -waitUntilCompleted and the completed handlers wait for the fence (rwa_wait_seq); the display waits
    # for the frame's GPU chains in our kernel as it does for metal2. air.args "air_sync=1" or the abtest token "airsync":
    # the air1 way.
    sub_once(a, "uint64_t\nrwa_flush_seq(struct rwa_device *device)\n{\n   RWA_GUARD();\n   if (!hakios_drm_last_seq)\n      return 0;\n",
             """#ifdef SWEET_IOS
/* ios-sweet (tools/air/patch-air.py): job numbers made of Gallium fences, in a ring of 64 */
#define SWEET_SEQ_RING 64
static pthread_mutex_t sweet_seq_lock = PTHREAD_MUTEX_INITIALIZER;
static struct pipe_fence_handle *sweet_seq_fence[SWEET_SEQ_RING];
static uint64_t sweet_seq_last;
static struct pipe_screen *sweet_seq_screen;

static int
sweet_seq_on(void)
{
   static int on = -1;

   if (on < 0) {
      char args[1024] = "";
      size_t n = sizeof(args) - 1;

      /* (SWEET_AIR_SYNC: the abtest token "airsync", set by SweetMTLDriver) */
      on = getenv("SWEET_AIR_SYNC") == NULL &&
           !(sysctlbyname("kern.bootargs", args, &n, NULL, 0) == 0 && strstr(args, "air_sync=1") != NULL);
   }
   return on;
}

static uint64_t
sweet_flush_seq(struct rwa_device *device)
{
   struct pipe_fence_handle *fence = NULL, *old = NULL;
   uint64_t seq;

   if (!sweet_seq_on())
      return 0;
   device->pipe->flush(device->pipe, &fence, 0);
   if (!fence)
      return 0;
   pthread_mutex_lock(&sweet_seq_lock);
   sweet_seq_screen = device->screen;
   seq = ++sweet_seq_last;
   old = sweet_seq_fence[seq % SWEET_SEQ_RING];
   sweet_seq_fence[seq % SWEET_SEQ_RING] = fence;
   pthread_mutex_unlock(&sweet_seq_lock);
   if (old) {
      /* the job 64 buffers ago: done long since, and waited for if not, so no number outlives an unfinished fence */
      device->screen->fence_finish(device->screen, NULL, old, OS_TIMEOUT_INFINITE);
      device->screen->fence_reference(device->screen, &old, NULL);
   }
   return seq;
}

static int
sweet_wait_seq(uint64_t seq, int64_t timeout_ns)
{
   struct pipe_fence_handle *fence = NULL;
   struct pipe_screen *screen;
   bool done;

   pthread_mutex_lock(&sweet_seq_lock);
   screen = sweet_seq_screen;
   if (screen != NULL && seq != 0 && seq <= sweet_seq_last && sweet_seq_last - seq < SWEET_SEQ_RING)
      screen->fence_reference(screen, &fence, sweet_seq_fence[seq % SWEET_SEQ_RING]);
   pthread_mutex_unlock(&sweet_seq_lock);
   if (fence == NULL)
      return 0;   /* older than the ring: waited for when its place was taken */
   done = screen->fence_finish(screen, NULL, fence, timeout_ns < 0 ? OS_TIMEOUT_INFINITE : (uint64_t)timeout_ns);
   screen->fence_reference(screen, &fence, NULL);
   return done ? 0 : -1;
}
#endif

uint64_t
rwa_flush_seq(struct rwa_device *device)
{
   RWA_GUARD();
   if (!hakios_drm_last_seq)
#ifdef SWEET_IOS
      return sweet_flush_seq(device);
#else
      return 0;
#endif
""")
    sub_once(a, "   return hakios_drm_wait_seq ? hakios_drm_wait_seq(seq, timeout_ns) : 0;\n",
             "#ifdef SWEET_IOS\n   return hakios_drm_wait_seq ? hakios_drm_wait_seq(seq, timeout_ns) : sweet_wait_seq(seq, timeout_ns);\n"
             "#else\n   return hakios_drm_wait_seq ? hakios_drm_wait_seq(seq, timeout_ns) : 0;\n#endif\n")

    # air4: the NIR panfrost is given, written out for a pipeline the driver names (sweet_air_dump_next, per thread: the
    # plug-in names a file before it builds a quarantined pipeline; tools/air/sweet_air_worker.cpp)
    sub_once(a, "static void *\nmake_stage_cso(struct rwa_device *device, nir_shader *nir, struct air_shader_info *info,\n",
             """#ifdef SWEET_IOS
static _Thread_local char sweet_dump_path[256];
FILE *open_memstream(char **bufp, size_t *sizep);    /* (declared again: -std=c11 may hide it) */
__attribute__((visibility("default"))) void sweet_air_dump_next(const char *path);

/* ios-sweet (tools/air/patch-air.py, air4): the next stages built on this thread are appended to `path` (NULL: none) */
void
sweet_air_dump_next(const char *path)
{
   snprintf(sweet_dump_path, sizeof(sweet_dump_path), "%s", path ? path : "");
}

/* air5: NIR's indentation made air_fetch4's dumps 1 MB of spaces (sweet-boot gives the last 1 MB of a file), so each
 * line goes out as "<indent>|<text>" */
static void
sweet_air_dump_stage(nir_shader *s)
{
   if (!sweet_dump_path[0])
      return;
   char *text = NULL;
   size_t size = 0;
   FILE *m = open_memstream(&text, &size);
   if (!m)
      return;
   nir_print_shader(s, m);
   /* air22: what decides the GPU's helper lanes and the tile reads, as the shader goes to panfrost */
   fprintf(m, "# air22 info: stage %d inputs_read 0x%llx outputs_written 0x%llx outputs_read 0x%llx",
           (int)s->info.stage, (unsigned long long)s->info.inputs_read,
           (unsigned long long)s->info.outputs_written, (unsigned long long)s->info.outputs_read);
   if (s->info.stage == MESA_SHADER_FRAGMENT)
      fprintf(m, " needs_quad_helper_invocations %d uses_discard %d uses_fbfetch_output %d",
              (int)s->info.fs.needs_quad_helper_invocations, (int)s->info.fs.uses_discard,
              (int)s->info.fs.uses_fbfetch_output);
   fprintf(m, "\\n");
   fclose(m);
   FILE *f = fopen(sweet_dump_path, "a");
   if (f && text) {
      for (char *line = text; *line;) {
         char *end = strchr(line, '\\n');
         size_t len = end ? (size_t)(end - line) : strlen(line);
         size_t indent = strspn(line, " ");
         if (indent > len)
            indent = len;
         fprintf(f, "%zu|%.*s\\n", indent, (int)(len - indent), line + indent);
         line += end ? len + 1 : len;
      }
   }
   if (f)
      fclose(f);
   free(text);
}
#endif

static void *
make_stage_cso(struct rwa_device *device, nir_shader *nir, struct air_shader_info *info,
""")
    sub_once(a, "   finalize_for_gallium(clone, device->screen);\n   if (info)\n      note_constant_reads(clone, info);\n",
             "   finalize_for_gallium(clone, device->screen);\n#ifdef SWEET_IOS\n   sweet_air_dump_stage(clone);\n#endif\n"
             "   if (info)\n      note_constant_reads(clone, info);\n")

    # air7: a constant buffer the shader reads at a run-time offset (note_constant_reads: unknown) was uploaded whole --
    # the rest of the Metal buffer, 175-650 KB a draw, read out of write-combined memory into panfrost's batch pool. Every
    # GPU hang of air_fetch6 (10 of 10) was in a batch whose pool went past 64 KB that way (0 hangs in 8970 batches that
    # stayed under it). The GPU sees 64 KB of a uniform buffer at most (panfrost's descriptor: 4096 entries of 16 bytes),
    # so more is never needed: at a 16-byte aligned offset the Metal buffer itself is bound (no copy), otherwise 64 KB are
    # uploaded. SWEET_AIR_UBO_UPLOAD=1: the old whole upload. Counted for the driver's 10 s line (sweet_air_ubo_stats).
    sub_once(a, "static int\nbind_stage(struct rwa_device *device, enum pipe_shader_type stage,\n",
             """#ifdef SWEET_IOS
/* ios-sweet (tools/air/patch-air.py, air7): constant buffers past the 64 KB a uniform buffer descriptor reaches */
#define SWEET_UBO_WINDOW 65536u
static unsigned long sweet_ubo_in_place, sweet_ubo_capped, sweet_ubo_largest;
__attribute__((visibility("default"))) void sweet_air_ubo_stats(unsigned long *in_place, unsigned long *capped,
                                                                unsigned long *largest);
void
sweet_air_ubo_stats(unsigned long *in_place, unsigned long *capped, unsigned long *largest)
{
   *in_place = __atomic_load_n(&sweet_ubo_in_place, __ATOMIC_RELAXED);
   *capped = __atomic_load_n(&sweet_ubo_capped, __ATOMIC_RELAXED);
   *largest = __atomic_load_n(&sweet_ubo_largest, __ATOMIC_RELAXED);
}

static bool
sweet_ubo_upload_whole(void)
{
   static int whole = -1;
   if (whole < 0) {
      const char *e = getenv("SWEET_AIR_UBO_UPLOAD");
      whole = e != NULL && e[0] == '1';
   }
   return whole;
}
#endif

static int
bind_stage(struct rwa_device *device, enum pipe_shader_type stage,
""")
    sub_once(a, """            cb.user_buffer = (const char *)b->map + boffset;
            cb.buffer_offset = 0;
            cb.buffer_size = (unsigned)want;
""", """#ifdef SWEET_IOS
            if (want > SWEET_UBO_WINDOW && !sweet_ubo_upload_whole()) {
               unsigned long largest = __atomic_load_n(&sweet_ubo_largest, __ATOMIC_RELAXED);
               while (want > largest &&
                      !__atomic_compare_exchange_n(&sweet_ubo_largest, &largest, (unsigned long)want, false,
                                                   __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
               }
               if (boffset % 16 == 0) {
                  /* the Metal buffer itself: panfrost pushes from its mapping as from a user buffer's */
                  __atomic_fetch_add(&sweet_ubo_in_place, 1, __ATOMIC_RELAXED);
                  cb.buffer = b->res;
                  cb.buffer_offset = (unsigned)boffset;
                  cb.buffer_size = SWEET_UBO_WINDOW;
                  pipe->set_constant_buffer(pipe, stage, r->index, false, &cb);
                  break;
               }
               __atomic_fetch_add(&sweet_ubo_capped, 1, __ATOMIC_RELAXED);
               want = SWEET_UBO_WINDOW;
            }
#endif
            cb.user_buffer = (const char *)b->map + boffset;
            cb.buffer_offset = 0;
            cb.buffer_size = (unsigned)want;
""")

    # air8: kernel 0182's line at every hang of air_fetch7: an AS0 page fault on an instruction fetch (translation fault,
    # level 3) at the first byte of a 64 KB address slot -- where a buffer starts, and where panfrost puts the first
    # blend shader of a draw (a 4 KB executable buffer each) or a shader bigger than its 4 KB slab. A GPU address is
    # never handed out twice, so a code address that is not mapped any more is a buffer that was closed while something
    # still ran or was about to run its code. panfrost's cache closes a buffer unused for 2 s; executable ones are now
    # kept (and reused) for the process's life instead: the GPU cannot fetch code from a closed buffer. A few MB at most
    # (blend shaders reuse them through the cache). SWEET_AIR_EXEC_EVICT=1: closed as before.
    bo = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_bo.c')
    sub_once(bo, "#include <stdio.h>\n", "#include <stdio.h>\n#include <stdlib.h>    /* ios-sweet (air8): getenv */\n")
    sub_once(bo, """      if (time.tv_sec - entry->last_used <= 2)
         break;
""", """#ifdef SWEET_IOS
      /* ios-sweet (patch-air.py, air8): executable buffers stay (the GPU fetched code from a closed one) */
      static int exec_evict = -1;
      if (exec_evict < 0) {
         const char *e = getenv("SWEET_AIR_EXEC_EVICT");
         exec_evict = e != NULL && e[0] == '1';
      }
      if ((entry->flags & PAN_BO_EXECUTE) && !exec_evict)
         continue;
#endif
      if (time.tv_sec - entry->last_used <= 2)
         break;
""")

    # air8: where such a code address can come from. On Bifrost a fragment shader's BLEND instruction for render target
    # n reads the n-th blend descriptor after the renderer state, and panfrost emits as many as the framebuffer has
    # colour buffers. CoreAnimation's pipelines declare two colour attachments ("A2" in nearly every label; air4's blend
    # lines: some write only attachment 1). A shader writing a target past the framebuffer's last one makes the GPU read
    # a descriptor panfrost never wrote: whatever an earlier batch left in that pool memory, often an earlier draw's
    # blend descriptor -- "blend shader at <a 4 KB executable buffer, offset 0>" -- long since closed: an instruction
    # fetch fault at the first byte of a 64 KB slot, the GPU stalled. Eight descriptors always (Bifrost has eight
    # targets), the ones past the framebuffer's off; counted for the driver's 10 s line (sweet_air_blend_stats).
    cs = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_cmdstream.c')
    sub_once(cs, """   unsigned rt_count = MAX2(ctx->pipe_framebuffer.nr_cbufs, 1);

   xfer =
      pan_pool_alloc_desc_aggregate(&batch->pool.base, PAN_DESC(RENDERER_STATE),
                                    PAN_DESC_ARRAY(rt_count, BLEND));
#endif
""", """   unsigned rt_count = MAX2(ctx->pipe_framebuffer.nr_cbufs, 1);
#if defined(SWEET_IOS) && PAN_ARCH >= 6
   /* ios-sweet (patch-air.py, air8): a descriptor for each of the eight targets a shader may write */
   const unsigned rt_alloc = MAX2(rt_count, 8);
#else
   const unsigned rt_alloc = rt_count;
#endif

   xfer =
      pan_pool_alloc_desc_aggregate(&batch->pool.base, PAN_DESC(RENDERER_STATE),
                                    PAN_DESC_ARRAY(rt_alloc, BLEND));
#endif
""")
    sub_once(cs, """#if PAN_ARCH >= 5
   panfrost_emit_blend(batch, xfer.cpu + pan_size(RENDERER_STATE),
                       blend_shaders);
#endif

   return xfer.gpu;
}
""", """#if PAN_ARCH >= 5
   panfrost_emit_blend(batch, xfer.cpu + pan_size(RENDERER_STATE),
                       blend_shaders);
#endif
#if defined(SWEET_IOS) && PAN_ARCH >= 6
   for (unsigned i = MAX2(batch->key.nr_cbufs, 1); i < rt_alloc; ++i) {
      struct mali_blend_packed *off =
         xfer.cpu + pan_size(RENDERER_STATE) + i * pan_size(BLEND);

      pan_pack(off, BLEND, cfg) {
         cfg.enable = false;
         cfg.internal.mode = MALI_BLEND_MODE_OFF;
      }
   }
#if PAN_ARCH == 7
   {
      const uint64_t written = ss->info.outputs_written >> FRAG_RESULT_DATA0;

      __atomic_fetch_add(&sweet_blend_draws, 1, __ATOMIC_RELAXED);
      if (rt_count < 64 && (written >> rt_count) != 0)
         __atomic_fetch_add(&sweet_blend_beyond, 1, __ATOMIC_RELAXED);
   }
   /* ios-sweet (patch-air.py, air12): the BLEND descriptor holds the low 32 bits of a blend shader's address, the GPU
    * takes the upper 32 from the fragment shader's (panfrost_emit_blend asserts it, release builds do not). In another
    * 4 GB the GPU fetches code elsewhere and hangs (air_fetch11: 23 times). Kernel 0185 gives executable buffers one
    * 4 GB; under an older kernel such a target is turned off instead of hanging the GPU. Counted for the 10 s line. */
   {
      bool with_shader = false;

      for (unsigned i = 0; i < rt_count && i < PIPE_MAX_COLOR_BUFS; ++i) {
         if (blend_shaders[i] == 0)
            continue;
         with_shader = true;

         uint64_t none = 0;

         if (__atomic_compare_exchange_n(&sweet_exec_first_blend, &none, blend_shaders[i], false, __ATOMIC_RELAXED,
                                         __ATOMIC_RELAXED))
            __atomic_store_n(&sweet_exec_first_fs, ss->bin.gpu, __ATOMIC_RELAXED);
         if (ss->bin.bo != NULL && (blend_shaders[i] >> 32) != (ss->bin.gpu >> 32)) {
            struct mali_blend_packed *off =
               xfer.cpu + pan_size(RENDERER_STATE) + i * pan_size(BLEND);

            pan_pack(off, BLEND, cfg) {
               cfg.enable = false;
               cfg.internal.mode = MALI_BLEND_MODE_OFF;
            }
            __atomic_fetch_add(&sweet_exec_split, 1, __ATOMIC_RELAXED);
         }
      }
      if (with_shader)
         __atomic_fetch_add(&sweet_exec_blend_draws, 1, __ATOMIC_RELAXED);
   }
#endif
#endif

   return xfer.gpu;
}
""")
    sub_once(cs, """static uint64_t
panfrost_emit_frag_shader_meta(struct panfrost_batch *batch)
{
""", """#if defined(SWEET_IOS) && PAN_ARCH == 7
/* ios-sweet (patch-air.py, air8): draws, and draws whose fragment shader writes a target past the framebuffer's */
static unsigned long sweet_blend_draws, sweet_blend_beyond;
__attribute__((visibility("default"))) void sweet_air_blend_stats(unsigned long *draws, unsigned long *beyond);
void
sweet_air_blend_stats(unsigned long *draws, unsigned long *beyond)
{
   *draws = __atomic_load_n(&sweet_blend_draws, __ATOMIC_RELAXED);
   *beyond = __atomic_load_n(&sweet_blend_beyond, __ATOMIC_RELAXED);
}

/* ios-sweet (patch-air.py, air12): draws with a blend shader, those whose blend shader is in another 4 GB than the
 * fragment shader (that target turned off), and the first blend shader's address with its fragment shader's */
static unsigned long sweet_exec_blend_draws, sweet_exec_split;
static uint64_t sweet_exec_first_blend, sweet_exec_first_fs;
__attribute__((visibility("default"))) void sweet_air_exec_stats(unsigned long *blend_draws, unsigned long *split,
                                                                 uint64_t *first_blend, uint64_t *first_fs);
void
sweet_air_exec_stats(unsigned long *blend_draws, unsigned long *split, uint64_t *first_blend, uint64_t *first_fs)
{
   *blend_draws = __atomic_load_n(&sweet_exec_blend_draws, __ATOMIC_RELAXED);
   *split = __atomic_load_n(&sweet_exec_split, __ATOMIC_RELAXED);
   *first_blend = __atomic_load_n(&sweet_exec_first_blend, __ATOMIC_RELAXED);
   *first_fs = __atomic_load_n(&sweet_exec_first_fs, __ATOMIC_RELAXED);
}
#endif

static uint64_t
panfrost_emit_frag_shader_meta(struct panfrost_batch *batch)
{
""")

    # air6: each batch panfrost sends is tagged in the shim's chain log ("jc <address> fragment air b<seq> WxH f<format>
    # d<draws>", air7: " p<pool buffers>/<varying pool buffers>"), so the kernel's "chain 0x... did not end" names the pass; the driver copies the log's tail when a
    # command buffer hangs (tools/air/sweet_air_worker.cpp)
    pj = os.path.join(tree, 'src/gallium/drivers/panfrost/pan_job.c')
    sub_once(pj, "static void\npanfrost_batch_submit(struct panfrost_context *ctx,\n",
             "#ifdef SWEET_IOS\n#include <mach/mach_time.h>\nvoid sweet_drm_chain_tag(const char *tag);    /* ios-sweet: the shim (sweet-drm) */\n#endif\n\n"
             "static void\npanfrost_batch_submit(struct panfrost_context *ctx,\n")
    sub_once(pj, "   ret = screen->vtbl.submit_batch(batch, &fb);\n",
             "#ifdef SWEET_IOS\n"
             "   {\n"
             "      char tag[160];\n"
             "      const struct pipe_surface *c0 = batch->key.nr_cbufs ? batch->key.cbufs[0] : NULL;\n"
             "      int at = snprintf(tag, sizeof(tag), \"air b%llu %ux%u f%d d%u%s%s p%u/%u\", (unsigned long long)batch->seqnum,\n"
             "               (unsigned)batch->key.width, (unsigned)batch->key.height, c0 ? (int)c0->format : -1,\n"
             "               (unsigned)batch->draw_count, batch->clear ? \" clear\" : \"\", batch->key.zsbuf ? \" zs\" : \"\",\n"
             "               panfrost_pool_num_bos(&batch->pool), panfrost_pool_num_bos(&batch->invisible_pool));\n"
             "      /* air35: each colour target -- A AFBC, U tiled, L linear, then c cleared, p preloaded (read back from\n"
             "       * memory), w written back or d discarded -- and the mach clock in us, the kernel's own time line */\n"
             "      for (unsigned i = 0; i < batch->key.nr_cbufs && i < 4 && at > 0 && at < (int)sizeof(tag) - 8; i++) {\n"
             "         const struct pipe_surface *cb = batch->key.cbufs[i];\n"
             "         uint64_t mod = cb && cb->texture ? pan_resource(cb->texture)->image.layout.modifier : DRM_FORMAT_MOD_INVALID;\n"
             "         at += snprintf(tag + at, sizeof(tag) - at, \"%s%c%s%s%s\", i ? \",\" : \" rt\",\n"
             "                        !cb ? '-' : drm_is_afbc(mod) ? 'A' : mod == DRM_FORMAT_MOD_LINEAR ? 'L' : 'U',\n"
             "                        fb.rts[i].clear ? \"c\" : \"\", fb.rts[i].preload ? \"p\" : \"\", fb.rts[i].discard ? \"d\" : \"w\");\n"
             "      }\n"
             "      if (at > 0 && at < (int)sizeof(tag) - 24) {\n"
             "         static mach_timebase_info_data_t tb;\n"
             "         if (tb.denom == 0)\n"
             "            mach_timebase_info(&tb);\n"
             "         snprintf(tag + at, sizeof(tag) - at, \" t%llu\",\n"
             "                  (unsigned long long)(mach_absolute_time() * tb.numer / tb.denom / 1000));\n"
             "      }\n"
             "      sweet_drm_chain_tag(tag);\n"
             "   }\n"
             "#endif\n"
             "   ret = screen->vtbl.submit_batch(batch, &fb);\n"
             "#ifdef SWEET_IOS\n"
             "   sweet_drm_chain_tag(NULL);\n"
             "#endif\n")

    # air2: a fragment function that stores to [[depth]] in a pipeline without a depth attachment. They refused it (on
    # their Adreno such a draw never came back); QuartzCore makes one (fixed_frag_lph_cph, label ..._IsrcN3Oc3mtc4) and
    # aborts when it is refused: "Metal failed to build render pipeline" ended the first window server of air1's phase
    # after 23 s. Apple's driver keeps the pipeline and the store goes nowhere: here the stores are taken out of the
    # shader, so it writes no depth at all and draws what it draws in colour.
    sub_once(a, """   if (out.fragment_writes_depth && !shape->depth_format) {
      say(why, why_size, "%s stores to [[depth]] and this pipeline has no depth attachment, "
                         "so there is nowhere for that store to go",
          render->finfo.entry_point ? render->finfo.entry_point : "the fragment function");
      goto fail;
   }
""", """   if (out.fragment_writes_depth && !shape->depth_format) {
#ifdef SWEET_IOS
      /* ios-sweet (tools/air/patch-air.py): the stores to [[depth]] taken out, as Apple's driver lets them go nowhere */
      unsigned dropped = 0;

      nir_foreach_function_impl(impl, fs) {
         nir_foreach_block(block, impl) {
            nir_foreach_instr_safe(instr, block) {
               if (instr->type != nir_instr_type_intrinsic)
                  continue;
               nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
               if (in->intrinsic != nir_intrinsic_store_deref)
                  continue;
               nir_deref_instr *d = nir_src_as_deref(in->src[0]);
               if (d && d->deref_type == nir_deref_type_var && d->var->data.location == FRAG_RESULT_DEPTH) {
                  nir_instr_remove(instr);
                  dropped++;
               }
            }
         }
         nir_metadata_preserve(impl, nir_metadata_control_flow);
      }
      /* and the output itself, so nothing downstream believes the shader writes a depth */
      nir_foreach_variable_with_modes(var, fs, nir_var_shader_out) {
         if (var->data.location == FRAG_RESULT_DEPTH)
            var->data.mode = nir_var_shader_temp;
      }
      nir_fixup_deref_modes(fs);
      fs->info.outputs_written &= ~BITFIELD64_BIT(FRAG_RESULT_DEPTH);
      out.fragment_writes_depth = 0;
      {
         static unsigned said;
         char line[200];

         if (said++ < 8) {
            snprintf(line, sizeof(line), "!rwm %s: %u stores to [[depth]] dropped (no depth attachment)",
                     render->finfo.entry_point ? render->finfo.entry_point : "a fragment function", dropped);
            sysctlbyname("kern.hakios.say", NULL, NULL, line, strlen(line));
         }
      }
#else
      say(why, why_size, "%s stores to [[depth]] and this pipeline has no depth attachment, "
                         "so there is nowhere for that store to go",
          render->finfo.entry_point ? render->finfo.entry_point : "the fragment function");
      goto fail;
#endif
   }
""")
    air15_mesa_fixes(tree, a, air)
    air38_mesa(tree)
    air42_mesa(tree)
    air44_mesa(tree)
    air45_mesa(tree)
    air46_mesa(tree)
    air47_mesa(tree)
    # air50 (the draws around the battery's double bolt) not applied since air61: it wrote a line of 300 characters for every draw
    # into its ring, some 0.2 ms of a frame of 60 draws, 0.8 ms of a heavy one; what it had to say is in fetch84's sweetair.log
    # air50_mesa(tree)
    air51_mesa(tree)
    air54_mesa(tree)
    air56_mesa(tree)
    air61_mesa(tree)
    air62_mesa(tree)
    air63_mesa(tree)
    air65_mesa(tree)
    print("patch-air mesa: ok")


def air13_diagnostics(hm):
    """air13 (2026-12-12): what CoreAnimation asks for where vector content is missing (the battery widget's ring, Control
    Center's glyphs) and where text turns grainy during the zoom. Bounded lines, "air13:" first, in sweetair.log:
    depth/stencil states (CoreAnimation clips with the stencil: HakiOS-MTK's notes of 15 November), render passes with a
    stencil or depth attachment (formats, sizes, load/store actions), samplers (filters, mip filter, LOD range), mipmap
    generation, textures made in the mask formats (A8 1, R8 10, RG8 30, stencil 253/260) and IOSurface textures in the
    formats 10/30 ('LA08': its in-place import is refused, air_fetch14/15) with the road they took. A count of each every
    512 passes. No behaviour changes."""
    # depth/stencil states: the first 32
    sub_once(hm, "\tstruct rwa_depth_stencil *made = mesa.depth_stencil_create(_mesa, &state, why,\n"
                 "\t\t\t\t\t\t\t\t   sizeof(why));\n",
             "\tstruct rwa_depth_stencil *made = mesa.depth_stencil_create(_mesa, &state, why,\n"
             "\t\t\t\t\t\t\t\t   sizeof(why));\n"
             "\t{\t/* ios-sweet air13 */\n"
             "\t\tstatic unsigned air13_ds;\n"
             "\t\tif (air13_ds++ < 32) {\n"
             "\t\t\trw_print(\"air13: depthstencil %u%s: depth cmp %u write %u; front cmp %u fail/zfail/pass %u/%u/%u \"\n"
             "\t\t\t\t \"r%x w%x; back cmp %u %u/%u/%u r%x w%x; label %s\\n\", air13_ds, made == NULL ? \" REFUSED\" : \"\",\n"
             "\t\t\t\t state.depth_compare_function, state.depth_write_enabled, state.front.compare_function,\n"
             "\t\t\t\t state.front.stencil_fail_operation, state.front.depth_fail_operation,\n"
             "\t\t\t\t state.front.depth_stencil_pass_operation, state.front.read_mask, state.front.write_mask,\n"
             "\t\t\t\t state.back.compare_function, state.back.stencil_fail_operation, state.back.depth_fail_operation,\n"
             "\t\t\t\t state.back.depth_stencil_pass_operation, state.back.read_mask, state.back.write_mask,\n"
             "\t\t\t\t [descriptor label] != nil ? [[descriptor label] UTF8String] : \"(none)\");\n"
             "\t\t}\n"
             "\t}\n")
    # render passes: the first 48 with a stencil or depth texture, and a count every 512 passes
    sub_once(hm, "\trwm_render_depth(&_state, ztex, rw_core_of(ztex), [za loadAction] == MTLLoadActionClear, [za clearDepth], stex,\n",
             "\t{\t/* ios-sweet air13 */\n"
             "\t\tstatic unsigned air13_passes, air13_zs, air13_said;\n"
             "\t\tid<MTLTexture> c0 = (id<MTLTexture>)[[[descriptor colorAttachments] objectAtIndexedSubscript:0] texture];\n"
             "\t\tid<MTLTexture> zt = (id<MTLTexture>)ztex, st = (id<MTLTexture>)stex;\n"
             "\t\tair13_passes++;\n"
             "\t\tif (ztex != nil || stex != nil) {\n"
             "\t\t\tair13_zs++;\n"
             "\t\t\tif (air13_said++ < 48) {\n"
             "\t\t\t\trw_print(\"air13: pass %u with depth/stencil: colour0 %lux%lu fmt %lu; depth %s %lux%lu fmt %lu load %lu store %lu \"\n"
             "\t\t\t\t\t \"clear %g; stencil %s %lux%lu fmt %lu load %lu store %lu clear %u%s\\n\", air13_passes,\n"
             "\t\t\t\t\t (unsigned long)[c0 width], (unsigned long)[c0 height], (unsigned long)[c0 pixelFormat],\n"
             "\t\t\t\t\t ztex != nil ? \"yes\" : \"no\", (unsigned long)[zt width], (unsigned long)[zt height],\n"
             "\t\t\t\t\t (unsigned long)[zt pixelFormat], (unsigned long)[za loadAction], (unsigned long)[za storeAction],\n"
             "\t\t\t\t\t [za clearDepth], stex != nil ? \"yes\" : \"no\", (unsigned long)[st width],\n"
             "\t\t\t\t\t (unsigned long)[st height], (unsigned long)[st pixelFormat], (unsigned long)[sa loadAction],\n"
             "\t\t\t\t\t (unsigned long)[sa storeAction], (unsigned)[sa clearStencil],\n"
             "\t\t\t\t\t ztex != nil && stex != nil && ztex != stex ? \" (two textures)\" : \"\");\n"
             "\t\t\t}\n"
             "\t\t}\n"
             "\t\tif (air13_passes % 512 == 0) {\n"
             "\t\t\trw_print(\"air13: %u passes, %u of them with depth/stencil\\n\", air13_passes, air13_zs);\n"
             "\t\t}\n"
             "\t}\n"
             "\trwm_render_depth(&_state, ztex, rw_core_of(ztex), [za loadAction] == MTLLoadActionClear, [za clearDepth], stex,\n")
    # samplers: the first 32
    sub_once(hm, "\tstruct rwa_sampler *sampler = mesa.sampler_create(_mesa, &state, why, sizeof(why));\n",
             "\tstruct rwa_sampler *sampler = mesa.sampler_create(_mesa, &state, why, sizeof(why));\n"
             "\t{\t/* ios-sweet air13 */\n"
             "\t\tstatic unsigned air13_smp;\n"
             "\t\tif (air13_smp++ < 32) {\n"
             "\t\t\trw_print(\"air13: sampler %u%s: min %u mag %u mip %u address %u/%u/%u norm %u aniso %u cmp %u lod %g..%g; label %s\\n\",\n"
             "\t\t\t\t air13_smp, sampler == NULL ? \" REFUSED\" : \"\", state.min_filter, state.mag_filter, state.mip_filter,\n"
             "\t\t\t\t state.address[0], state.address[1], state.address[2], state.normalized_coordinates,\n"
             "\t\t\t\t state.max_anisotropy, state.compare_function, state.lod_min, state.lod_max,\n"
             "\t\t\t\t [descriptor label] != nil ? [[descriptor label] UTF8String] : \"(none)\");\n"
             "\t\t}\n"
             "\t}\n")
    # mipmaps: the first 24 asked for, and a count every 64
    sub_once(hm, "- (void)generateMipmapsForTexture:(id)texture\n{\n",
             "- (void)generateMipmapsForTexture:(id)texture\n{\n"
             "\t{\t/* ios-sweet air13 */\n"
             "\t\tstatic unsigned air13_mips;\n"
             "\t\tair13_mips++;\n"
             "\t\tif (air13_mips <= 24 || air13_mips % 64 == 0) {\n"
             "\t\t\trw_print(\"air13: mipmaps %u asked: %lux%lu fmt %lu, %lu levels, ours %d\\n\", air13_mips,\n"
             "\t\t\t\t (unsigned long)[(id<MTLTexture>)texture width], (unsigned long)[(id<MTLTexture>)texture height], (unsigned long)[(id<MTLTexture>)texture pixelFormat],\n"
             "\t\t\t\t (unsigned long)[(id<MTLTexture>)texture mipmapLevelCount], [texture isKindOfClass:[HakiosMetalTexture class]] ? 1 : 0);\n"
             "\t\t}\n"
             "\t}\n")
    # textures in the mask and stencil formats: the first 48
    sub_once(hm, "\tstruct rwa_texture *texture = mesa.texture_create(_mesa, &shape, why, sizeof(why));\n\n"
                 "\tif (texture == NULL) {\n\t\trw_print(\"%s\\n\", why);\n\t\treturn nil;\n\t}\n"
                 "\treturn [[HakiosMetalTexture alloc] initWithHakiosDevice:self\n",
             "\tstruct rwa_texture *texture = mesa.texture_create(_mesa, &shape, why, sizeof(why));\n\n"
             "\t{\t/* ios-sweet air13 */\n"
             "\t\tstatic unsigned air13_tex;\n"
             "\t\tconst unsigned f = shape.pixel_format;\n"
             "\t\tif ((f == 1 || f == 10 || f == 30 || f == 252 || f == 253 || f == 255 || f == 260 || f == 261) &&\n"
             "\t\t    air13_tex++ < 48) {\n"
             "\t\t\trw_print(\"air13: texture fmt %u %ux%u, %u levels, usage %#x, storage %lu%s\\n\", f, shape.width, shape.height,\n"
             "\t\t\t\t shape.mip_levels, shape.usage, (unsigned long)[descriptor storageMode],\n"
             "\t\t\t\t texture == NULL ? \" REFUSED\" : \"\");\n"
             "\t\t}\n"
             "\t}\n"
             "\tif (texture == NULL) {\n\t\trw_print(\"%s\\n\", why);\n\t\treturn nil;\n\t}\n"
             "\treturn [[HakiosMetalTexture alloc] initWithHakiosDevice:self\n")
    # IOSurface textures in 10 and 30 (LA08): every one of the first 48, with the road
    sub_once(hm, "\tstruct rwm_texture *core = rwm_surface_import(_mesa, (IOSurfaceRef)s, (unsigned)p, &shape, rw_in_place, NULL,\n"
                 "\t\t\t\t\t\t      &road, why, sizeof(why));\n",
             "\tstruct rwm_texture *core = rwm_surface_import(_mesa, (IOSurfaceRef)s, (unsigned)p, &shape, rw_in_place, NULL,\n"
             "\t\t\t\t\t\t      &road, why, sizeof(why));\n"
             "\t{\t/* ios-sweet air13 */\n"
             "\t\tstatic unsigned air13_sfc;\n"
             "\t\tif ((shape.pixel_format == 10 || shape.pixel_format == 30) && air13_sfc++ < 48) {\n"
             "\t\t\trw_print(\"air13: surface texture fmt %u %ux%u usage %#x: %s (road %d)\\n\", shape.pixel_format, shape.width,\n"
             "\t\t\t\t shape.height, shape.usage, core == NULL ? \"NONE\" : \"made\", core == NULL ? -1 : (int)road.kind);\n"
             "\t\t}\n"
             "\t}\n")


def air14_census_and_black(hm):
    """air14 (2026-12-12, after air_fetch16: no stencil, no LA08, nothing quarantined -- the draws of the missing glyphs
    run and come out wrong or transparent). Two things, both in hakiosmetal.m:

    1. A census: every 10 s of a process that drew, "air14 census Ns: N binds, K pipelines: label=count ..." (labels
       without "com.apple.coreanimation.draw.", the 48 most bound), printed only when the window has a pipeline not
       seen before in the process or one named in air_black; at most 150 windows a process. Opening Control Center or
       the widget page then shows which pipelines draw them, with no clock needed.
    2. air.args "air_black=SUB1,SUB2,..." (up to 8 substrings of 31 characters): a pipeline whose label contains one is
       built with its colour attachments' blending forced to rgb Zero/Zero, alpha One/Zero -- every fragment it makes
       writes opaque black. If the missing glyphs come out black, their draws make fragments and the colour is what is
       wrong; if nothing shows, the fragments are lost before. Said once a pipeline ("air14: black: LABEL")."""
    sub_once(hm, "\tshape.color_blend_count = 8;\n",
             "\tshape.color_blend_count = 8;\n"
             "\t{\t/* ios-sweet air14: air_black=SUB,... -- this pipeline's fragments written as opaque black */\n"
             "\t\tstatic char subs[8][32];\n"
             "\t\tstatic int nsubs = -1;\n"
             "\t\tconst char *lab = [[descriptor label] UTF8String];\n"
             "\t\tif (nsubs < 0) {\n"
             "\t\t\tconst char *args = rwm_boot_args(), *at = strstr(args, \"air_black=\");\n"
             "\t\t\tnsubs = 0;\n"
             "\t\t\tif (at != NULL && (at == args || at[-1] == ' ')) {\n"
             "\t\t\t\tat += strlen(\"air_black=\");\n"
             "\t\t\t\twhile (*at != '\\0' && *at != ' ' && nsubs < 8) {\n"
             "\t\t\t\t\tsize_t n = strcspn(at, \", \");\n"
             "\t\t\t\t\tif (n > 0 && n < sizeof(subs[0])) {\n"
             "\t\t\t\t\t\tmemcpy(subs[nsubs], at, n);\n"
             "\t\t\t\t\t\tsubs[nsubs++][n] = '\\0';\n"
             "\t\t\t\t\t}\n"
             "\t\t\t\t\tat += n;\n"
             "\t\t\t\t\tif (*at == ',') {\n"
             "\t\t\t\t\t\tat++;\n"
             "\t\t\t\t\t}\n"
             "\t\t\t\t}\n"
             "\t\t\t}\n"
             "\t\t\tif (nsubs > 0) {\n"
             "\t\t\t\trw_print(\"air14: black: pipelines whose label contains one of %d substring(s) write opaque black (air_black)\\n\", nsubs);\n"
             "\t\t\t}\n"
             "\t\t}\n"
             "\t\tfor (int k = 0; lab != NULL && k < nsubs; k++) {\n"
             "\t\t\tif (strstr(lab, subs[k]) != NULL) {\n"
             "\t\t\t\tfor (unsigned i = 0; i < 8; i++) {\n"
             "\t\t\t\t\tif (shape.color_format[i] == 0) {\n"
             "\t\t\t\t\t\tcontinue;\n"
             "\t\t\t\t\t}\n"
             "\t\t\t\t\tshape.color_blend[i].blending_enabled = 1;\n"
             "\t\t\t\t\tshape.color_blend[i].rgb_blend_operation = 0;            /* MTLBlendOperationAdd */\n"
             "\t\t\t\t\tshape.color_blend[i].alpha_blend_operation = 0;\n"
             "\t\t\t\t\tshape.color_blend[i].source_rgb_blend_factor = 0;        /* MTLBlendFactorZero */\n"
             "\t\t\t\t\tshape.color_blend[i].destination_rgb_blend_factor = 0;\n"
             "\t\t\t\t\tshape.color_blend[i].source_alpha_blend_factor = 1;      /* MTLBlendFactorOne */\n"
             "\t\t\t\t\tshape.color_blend[i].destination_alpha_blend_factor = 0;\n"
             "\t\t\t\t}\n"
             "\t\t\t\trw_print(\"air14: black: %s (matches %s)\\n\", lab, subs[k]);\n"
             "\t\t\t\tbreak;\n"
             "\t\t\t}\n"
             "\t\t}\n"
             "\t}\n")
    sub_once(hm, "#include <string.h>\n", "#include <string.h>\n#include <time.h>          /* ios-sweet air14 */\n")
    sub_once(hm, "- (void)setRenderPipelineState:(id)state\n{\n\tHakiosMetalRenderPipeline *p = state;\n\n",
             "- (void)setRenderPipelineState:(id)state\n{\n\tHakiosMetalRenderPipeline *p = state;\n\n"
             "\tsweet_air14_census([[p label] UTF8String]);       /* ios-sweet air14 */\n")
    # the census itself, a C function before the class that calls it
    sub_once(hm, "@implementation HakiosMetalRenderPipeline\n", r'''/* ios-sweet (tools/air/patch-air.py, air14): which pipelines draw, 10 s at a time (see air14_census_and_black) */
#define AIR14_MAX 256
static pthread_mutex_t air14_lock = PTHREAD_MUTEX_INITIALIZER;
static char *air14_label[AIR14_MAX];
static unsigned air14_count[AIR14_MAX];
static unsigned air14_n, air14_binds, air14_windows;
static int air14_new;
static time_t air14_start;

static int
air14_black_named(const char *label)
{
	const char *args = rwm_boot_args(), *at = strstr(args, "air_black=");

	if (at == NULL || (at != args && at[-1] != ' ')) {
		return 0;
	}
	at += strlen("air_black=");
	while (*at != '\0' && *at != ' ') {
		size_t n = strcspn(at, ", ");
		char sub[32];

		if (n > 0 && n < sizeof(sub)) {
			memcpy(sub, at, n);
			sub[n] = '\0';
			if (strstr(label, sub) != NULL) {
				return 1;
			}
		}
		at += n;
		if (*at == ',') {
			at++;
		}
	}
	return 0;
}

static void
sweet_air14_census(const char *label)
{
	static const char prefix[] = "com.apple.coreanimation.draw.";
	const time_t now = time(NULL);
	unsigned i;

	if (label == NULL) {
		label = "(none)";
	}
	if (strncmp(label, prefix, sizeof(prefix) - 1) == 0) {
		label += sizeof(prefix) - 1;
	}
	pthread_mutex_lock(&air14_lock);
	if (air14_start == 0) {
		air14_start = now;
	}
	if (now - air14_start >= 10 && air14_binds > 0) {
		int named = 0;

		for (i = 0; i < air14_n; i++) {
			if (air14_count[i] != 0 && air14_black_named(air14_label[i])) {
				named = 1;
			}
		}
		if ((air14_new || named) && air14_windows < 150) {
			char line[3600];
			int len = snprintf(line, sizeof(line), "air14 census %lds: %u binds:", (long)(now - air14_start), air14_binds);
			unsigned said = 0;

			air14_windows++;
			while (said < 48 && len > 0 && (size_t)len < sizeof(line) - 80) {
				unsigned best = AIR14_MAX;

				for (i = 0; i < air14_n; i++) {
					if (air14_count[i] != 0 && (best == AIR14_MAX || air14_count[i] > air14_count[best])) {
						best = i;
					}
				}
				if (best == AIR14_MAX) {
					break;
				}
				len += snprintf(line + len, sizeof(line) - len, " %s=%u", air14_label[best], air14_count[best]);
				air14_count[best] = 0;
				said++;
			}
			rw_print("%s\n", line);
		}
		for (i = 0; i < air14_n; i++) {
			air14_count[i] = 0;
		}
		air14_binds = 0;
		air14_new = 0;
		air14_start = now;
	}
	for (i = 0; i < air14_n; i++) {
		if (strcmp(air14_label[i], label) == 0) {
			break;
		}
	}
	if (i == air14_n && air14_n < AIR14_MAX) {
		air14_label[air14_n] = strdup(label);
		if (air14_label[air14_n] != NULL) {
			air14_n++;
			air14_new = 1;
		} else {
			i = AIR14_MAX;
		}
	}
	if (i < air14_n) {
		air14_count[i]++;
	}
	air14_binds++;
	pthread_mutex_unlock(&air14_lock);
}

@implementation HakiosMetalRenderPipeline
''')


def plugin(hk, out, air):
    src = os.path.join(hk, 'userland', 'src')
    os.makedirs(out, exist_ok=True)
    names = ['hakiosmetal.m']
    shutil.copy(os.path.join(src, 'hakiosmetal.m'), os.path.join(out, 'hakiosmetal.m'))
    metal = os.path.join(out, 'metal')
    shutil.rmtree(metal, ignore_errors=True)
    shutil.copytree(os.path.join(src, 'metal'), metal)
    shutil.copy(os.path.join(hk, 'tools', 'mesa', 'air', 'air_metal.h'), os.path.join(out, 'air_metal.h'))
    for f in ('sweet_air_glue.h', 'sweet_air_say.c', 'sweet_air_log.c'):
        shutil.copy(os.path.join(air, f), os.path.join(out, f))
    # their log.cpp printed to standard output; rwm_print is sweet_air_log.c's
    os.remove(os.path.join(metal, 'log.cpp'))

    files = [os.path.join(out, 'hakiosmetal.m')] + [os.path.join(metal, f) for f in sorted(os.listdir(metal))]
    lib_refs = 0
    for p in files:
        s = rd(p)
        lib_refs += s.count('"/hakios/lib/libhakiosair.dylib"')
        s = s.replace('"/hakios/lib/libhakiosair.dylib"', '"/usr/local/lib/libsweet-air.dylib"')
        s = s.replace('"/hakios/share/', '"/usr/local/share/sweet/air/')
        wr(p, s)
    if lib_refs < 3:
        sys.exit("patch-air: the compiler library's path was found %d times (air.cpp, perf.cpp, drawable.cpp)" % lib_refs)
    for p in files:
        if '/hakios/lib/' in rd(p).replace('/hakios/lib/libhakiosair.dylib', ''):
            print("patch-air: note: %s still names /hakios/lib/ (a comment?)" % os.path.basename(p))

    # the in-place import (a texture over an IOSurface's own memory): their kernel described the surface through the
    # HakiosGPU service (kHakiosSurface 0x7e); here IOSurface's own calls describe it and the compiler library imports
    # its pages (sweet_air_mesa.c). air.args "air_inplace=0" turns it off: every surface then takes their copy roads.
    d = os.path.join(metal, 'drawable.cpp')
    sub_once(d, "#include <IOKit/IOKitLib.h>\n#include <dlfcn.h>\n",
             "#include <IOKit/IOKitLib.h>\n#include <IOSurface/IOSurfaceRef.h>\n#include <dlfcn.h>\n"
             "extern \"C\" bool rwm_boot_arg(const char *text);\n")
    s = rd(d)
    begin_mark = "\tconnection = rwd_shared_connection();\n"
    end_mark = "\tif (rwd_surface_describe(connection, id, &surface, why, why_size) != 0) {\n\t\treturn NULL;\n\t}\n"
    begin, end = s.find(begin_mark), s.find(end_mark)
    if s.count(begin_mark) != 1 or s.count(end_mark) != 1 or not 0 <= begin < end:
        sys.exit("patch-air: drawable.cpp: the describe block was not found as expected")
    s = s[:begin] + """\t/* ios-sweet: no HakiosGPU service; the surface described by IOSurface itself (tools/air/patch-air.py) */
\tconnection = 0;
\t(void)connection;
\tif (rwm_boot_arg("air_inplace=0")) {
\t\trwd_say(why, why_size, "in-place import off (air_inplace=0 in /var/sweet/air.args)");
\t\treturn NULL;
\t}
\tmemset(&surface, 0, sizeof(surface));
\tsurface.surface = id;
\tsurface.width = (uint32_t)IOSurfaceGetWidth((IOSurfaceRef)iosurface);
\tsurface.height = (uint32_t)IOSurfaceGetHeight((IOSurfaceRef)iosurface);
\tsurface.pixelFormat = (uint32_t)IOSurfaceGetPixelFormat((IOSurfaceRef)iosurface);
\tsurface.planes = (uint32_t)IOSurfaceGetPlaneCount((IOSurfaceRef)iosurface);
\tsurface.rowBytes = (uint32_t)IOSurfaceGetBytesPerRow((IOSurfaceRef)iosurface);
\tsurface.size = (uint64_t)IOSurfaceGetAllocSize((IOSurfaceRef)iosurface);
\tsurface.offset = 0;
""" + s[end + len(end_mark):]
    wr(d, s)
    # (the rest of their file stays: rwd_shared_connection and the kernel calls are no longer reached from here)

    # air2: the pipeline warm-up reads QuartzCore's functions from its own library here, not from the macOS copy their
    # port carried (camtl=1); the recipes come from tools/air/rwm-recipes.txt (air-ios.yml installs it)
    sub_once(os.path.join(out, 'hakiosmetal.m'), '@"/usr/local/share/sweet/air/QuartzCore-default.metallib"',
             '@"/System/Library/Frameworks/QuartzCore.framework/default.metallib"')

    # The Mali does not snoop the processor's caches. Their kernel kept surfaces coherent for them; ours does not (metal2
    # cleans every shared surface at commit). So at -commit: a surface the buffer READS in place (another process's layer,
    # which its CPU keeps drawing) and one it DRAWS into in place are cleaned and invalidated before the GPU touches them.
    # air3: by metal2's rules, in sweet_air_worker.cpp (sweet_air_clean_commit): the display's own surfaces left to the
    # kernel (fbcaps bit 0), the rest shared among the cores. air.args "air_noclean=1": none; "air_cleanall=1" or the abtest
    # token "aircleanall": every surface on the committing thread, as air2 did.
    # air4 (sweet_air_worker.cpp): the same call also keeps a record of the buffer (its pipelines -- quarantined ones not
    # rasterized, new ones waited for after the run -- and its targets, invalidated when the GPU is done with it, the
    # kernel no longer doing it: mode 3), and a texture over a surface is invalidated before -getBytes: reads it; a
    # quarantined pipeline's NIR is written out when it is built.
    cb = os.path.join(metal, 'cmdbuf.cpp')
    hooks = ('extern "C" void sweet_air_commit(struct rwm_command *c, struct rwm_work *const *works, unsigned count,\n'
             '\t\t\t\t const char *(*label)(void *pipeline));\n'
             'extern "C" void sweet_air_begin(const struct rwm_command *c);\n'
             'extern "C" void sweet_air_ran(struct rwm_command *c, bool sent);\n'
             'extern "C" void sweet_air_completed(struct rwm_command *c);\n')
    sub_once(cb, '#include "rwm.h"\n', '#include "rwm.h"\n\n' + hooks)
    sub_once(cb, "\tc->status = RWM_CB_ENQUEUED;    /* nothing is pending yet */\n",
             "\tc->status = RWM_CB_ENQUEUED;    /* nothing is pending yet */\n"
             "\tsweet_air_begin(c);     /* ios-sweet air52: by which road CoreAnimation came here */\n")
    sub_once(cb, "\tif (inuse_wanted()) {\n\t\trwm_works_sampled(works, count, &c->sampled);\n\t}\n",
             "\tif (inuse_wanted()) {\n\t\trwm_works_sampled(works, count, &c->sampled);\n\t}\n"
             "\tsweet_air_commit(c, works, count, label);   /* ios-sweet: what it reads and draws in place, before the GPU does */\n")
    sub_once(cb, "\tc->status = ran == 0 ? RWM_CB_SCHEDULED : RWM_CB_ERROR;\n",
             "\tc->status = ran == 0 ? RWM_CB_SCHEDULED : RWM_CB_ERROR;\n"
             "\tsweet_air_ran(c, ran == 0);     /* ios-sweet: new pipelines waited for (air4) */\n")
    sub_once(cb, "\t\tc->status = RWM_CB_COMPLETED;\n\t\treturn 0;\n\t}\n",
             "\t\tsweet_air_completed(c);        /* ios-sweet (air4) */\n\t\tc->status = RWM_CB_COMPLETED;\n\t\treturn 0;\n\t}\n")
    sub_once(cb, "\tc->status = RWM_CB_COMPLETED;   /* the fence has been paid, and only now */\n",
             "\tsweet_air_completed(c);        /* ios-sweet (air4) */\n"
             "\tc->status = RWM_CB_COMPLETED;   /* the fence has been paid, and only now */\n")
    pl = os.path.join(metal, 'pipeline.cpp')
    sub_once(pl, '#include "rwm.h"\n', '#include "rwm.h"\n\n'
             'extern "C" void sweet_air_compile_label(const char *label);\n'
             'extern "C" void sweet_air_compile_dump(bool before);\n')
    sub_once(pl, "\trwm_compile_lock();     /* (one build at a time: the warm-up thread builds too) */\n",
             "\trwm_compile_lock();     /* (one build at a time: the warm-up thread builds too) */\n"
             "\tsweet_air_compile_label(label);        /* ios-sweet: a quarantined pipeline's NIR written out (air4) */\n")
    sub_once(pl, "\tc->render = air->render_create(c->device, r->vertex, r->vertex_size, nullptr, r->fragment, r->fragment_size,\n"
                 "\t\t\t\t       nullptr, c->shape, c->info, c->why, c->why_size);\n",
             "\tsweet_air_compile_dump(true);\n"
             "\tc->render = air->render_create(c->device, r->vertex, r->vertex_size, nullptr, r->fragment, r->fragment_size,\n"
             "\t\t\t\t       nullptr, c->shape, c->info, c->why, c->why_size);\n"
             "\tsweet_air_compile_dump(false);\n")
    tx = os.path.join(metal, 'texture.cpp')
    sub_once(tx, '#include "rwm.h"\n', '#include "rwm.h"\n\nextern "C" void sweet_air_before_cpu_read(const struct rwm_texture *texture);\n')
    # air6: a texture's size and format, for the lines about a hung command buffer
    with open(tx, 'a') as f:
        f.write('\n/* ios-sweet (tools/air/patch-air.py, air6): a texture\'s size and Metal pixel format */\n'
                'extern "C" void\nsweet_air_texture_shape(const struct rwm_texture *texture, unsigned *width, unsigned *height,\n'
                '\t\t\tunsigned *format)\n{\n'
                '\t*width = texture != nullptr ? texture->shape.width : 0;\n'
                '\t*height = texture != nullptr ? texture->shape.height : 0;\n'
                '\t*format = texture != nullptr ? texture->shape.pixel_format : 0;\n}\n')
    sub_once(tx, '\trwm_worker_drain("getBytes");\n', '\trwm_worker_drain("getBytes");\n\tsweet_air_before_cpu_read(texture);       /* ios-sweet (air4) */\n')

    air13_diagnostics(os.path.join(out, 'hakiosmetal.m'))
    air14_census_and_black(os.path.join(out, 'hakiosmetal.m'))
    air18_plugin(out)
    air19_plugin(out)
    # air16: air.args "air_noblend=1" -- every pipeline's colour attachments without hardware blending (with
    # rwm_xm_blend=0 and air_fetchtest=1 the decisive fetch test: flat 128 red = the read gives 0, steps = it works).
    # In rwm_xm_blend_apply, which the warm-up's recipes and the pipelines made at a draw both go through.
    sub_once(os.path.join(out, 'metal', 'recipes.cpp'),
             "rwm_xm_blend_apply(const char *label, struct rwa_render_shape *shape)\n{\n\tstatic int on = -1;\n",
             "rwm_xm_blend_apply(const char *label, struct rwa_render_shape *shape)\n{\n\tstatic int on = -1;\n"
             "\tstatic int noblend = -1;     /* ios-sweet air16: air_noblend=1 */\n\n"
             "\tif (noblend < 0) {\n\t\tnoblend = rwm_boot_arg(\"air_noblend=1\") ? 1 : 0;\n"
             "\t\tif (noblend) {\n\t\t\trwm_print(\"air16: hardware blending off in every pipeline (air_noblend=1)\\n\");\n\t\t}\n\t}\n"
             "\tif (noblend) {\n\t\tfor (unsigned i = 0; i < 8; i++) {\n\t\t\tshape->color_blend[i].blending_enabled = 0;\n\t\t}\n"
             "\t\treturn;\n\t}\n")

    # air3: the compiler library's big stack on a thread kept for each caller, the display thread's bound to its core
    # (sweet_air_worker.cpp); theirs, a thread made and joined for every call, stays as rwm_on_big_stack_percall
    # (SWEET_AIR_PERCALL, abtest token "aircall", air.args "air_percall=1")
    shutil.copy(os.path.join(air, 'sweet_air_worker.cpp'), os.path.join(metal, 'sweet_air_worker.cpp'))
    sub_once(os.path.join(metal, 'worker.cpp'),
             'extern "C" void\nrwm_on_big_stack(void (*fn)(void *context), void *context)\n{\n\tpthread_attr_t attr;\n',
             'extern "C" void\nrwm_on_big_stack_percall(void (*fn)(void *context), void *context)\n{\n\tpthread_attr_t attr;\n')

    # Function constants without Apple's compiler service (their src/inject.c, camtl=1): MTLFunctionConstantValues keeps
    # the values CoreAnimation sets, -newFunctionWithName:constantValues: and -newFunctionWithDescriptor:error: answer the
    # plain function with those values attached (hakiosFunctionConstants), which hakiosmetal.m hands to the compiler
    # library when it builds the pipeline. SweetMTLDriver calls sweet_air_specialize() in every process it gives this
    # driver (not with /var/sweet/air-nospecialize).
    # air21 (2026-12-13): from their 157adaa (tools/air/hk-inject-fc-157adaa.c), not from the pin's inject.c. Every
    # recipe of air_fetch20-26 built from QuartzCore's own functions -- the 26 of the uber-shader fixed_frag_lph_cph, the
    # blurs -- was built with NO constant ("|fixed_vert_lph_spc|fixed_frag_lph_cph||"): CoreAnimation 16.7 sends
    # -[_MTLLibrary newFunctionWithDescriptor:error:] and the descriptor holds a COPY of the values, which carries nothing
    # of what was kept on the original -- what 157adaa found on iOS 27 ("fixed_frag_lph_cph built with no constant at
    # all: every fc_has_image, the image count and the blend were zero, so no layer sampled an image"). Here the S1 uber
    # pipelines wrote colour 0 where Apple's own S1 pipelines write colour 1 (air19 lines): the glyph masks drawn into
    # nothing. Their "!!fc" lines (80 a process here, 12 theirs) say how many values reached each function.
    inj = rd(os.path.join(air, 'hk-inject-fc-157adaa.c'))
    a = inj.find("typedef struct { unsigned long location, length; } NSRangeLike;\n")
    b0 = inj.find("static void\nspecialize_without_apple(void)\n{\n")
    b = inj.find("\n}\n", b0)
    if a < 0 or b0 < a or b < 0 or 'copyWithZone:' not in inj:
        sys.exit("patch-air: hk-inject-fc-157adaa.c: the function-constant hooks were not found as expected")
    hooks = inj[a:b + 3]
    if hooks.count("\tif (said >= 12) {\n") != 1:
        sys.exit("patch-air: hk-inject-fc-157adaa.c: fc_note's limit not found")
    hooks = hooks.replace("\tif (said >= 12) {\n", "\tif (said >= 80) {     /* ios-sweet air21: 12 theirs */\n")
    wr(os.path.join(out, 'sweet_air_specialize.c'), '''/*
 * Generated by ios-sweet tools/air/patch-air.py from HakiOS-MTK's userland/src/inject.c at 157adaa (github.com/
 * oosexgang/xnu-kernel-mtk-helio, MIT; tools/air/hk-inject-fc-157adaa.c): its function-constant hooks (camtl=1), with
 * say() and sysctlbyname("kern.hakios.say") writing to sweetair.log and "kern.bootargs" carrying /var/sweet/air.args
 * (sweet_air_say.c).
 */
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

void sweet_air_line(const char *text, size_t len);
int sweet_air_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen);
#define sysctlbyname sweet_air_sysctlbyname
__attribute__((visibility("default"))) void sweet_air_specialize(void);

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	char line[600];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	sweet_air_line(line, strlen(line));
}

''' + hooks + '''
void sweet_air_specialize(void)
{
	static int done;

	if (!done) {
		done = 1;
		specialize_without_apple();
	}
}
''')
    air21_plugin(out)
    air22_plugin(out)
    # air40 (2026-12-20): air35 OFF. air's own framebuffer shots (sweetair-shot-*) show that from the first boot with
    # air35 (round 58) QuartzCore loses everything that goes through its masks and backdrops: square badges and
    # widgets, no dock or folder material, no lock-screen clock, badge numbers gone, and after a backboardd restart
    # no wallpaper or icons; round 56 (drop-air34, no air35) is whole. Without the method QuartzCore keeps its
    # second (scratch) target as up to round 57. tools/air/README.md "air40".
    # air35_plugin(out)
    air37_plugin(out)
    air38_plugin(out)
    air42_plugin(out)
    air43_plugin(out)
    air48_plugin(out)
    print("patch-air plugin: ok (%d files, sweet_air_specialize.c from %d lines of 157adaa's inject.c)" % (len(files), hooks.count("\n")))


if __name__ == '__main__':
    if len(sys.argv) == 5 and sys.argv[1] == 'mesa':
        mesa(sys.argv[2], sys.argv[3], sys.argv[4])
    elif len(sys.argv) == 5 and sys.argv[1] == 'plugin':
        plugin(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)
