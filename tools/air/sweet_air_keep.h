/*
 * air65 (ios-sweet, 2026-12-23): what has not changed on the screen is kept and not drawn again. Included twice by the library's
 * air_metal.c (patch-air.py, air65_mesa): part 1 before its pipelines, part 2 after rwa_render_draw's own body, whose private
 * structures it reads.
 *
 * What it is for. In every frame of an animation CoreAnimation draws the whole screen anew, from the wallpaper up: the home
 * screen's pass (37 to 46 draws at 750x1670) costs the Mali-G52 6.3 to 6.5 ms of the 16.7 a frame has, in every single frame,
 * also while the notification centre comes down over a home screen that does not move, and the processor some 1.3 ms to encode
 * (round 85: the names of air63 against the kernel's times). It is five or six layers as large as the screen, all blended.
 *
 * What is done. The draws of a pass as large as the screen are compared, one by one, with those of the passes before: everything
 * each of them reads (its pipeline, the constants and vertices its shaders load, which textures and which state of their
 * contents). When the same draws have begun passes before, their picture is kept: they are drawn once into a texture of the
 * library's own. From then on a pass that begins with those draws begins with that picture, one draw, and the rest is drawn
 * over it as always.
 *
 *    before     wallpaper, its layers, 24 icons, the dock | what moves          6.4 ms | ...
 *    now        the kept picture                          | what moves          about 1 ms | ...
 *
 * How it stays right.
 *  - Bytes are compared, not sums of them: a pass takes a kept picture only if all that its draws load is the same, bit for bit.
 *    What they do not load is left out (the space between vertices, constants of other effects): it is whatever was there.
 *  - A texture is known by a number of its own, never given twice, and by its last write: every road into one goes through this
 *    library (a texture over a buffer is refused by the Metal side) but for those over an IOSurface, which another process may
 *    write at any time: a draw that samples one ends the comparison.
 *  - While draws agree with a kept picture that is not complete yet they are held, not drawn. When the next one differs, or the
 *    pass ends, or anything they use is about to change or go, they are drawn after all, in their order, where they were meant.
 *    (The Metal side runs a command buffer's draws in one go at its commit and keeps what they use until the GPU is done.)
 *  - What a pass finds in its target must not matter to them. The pass is cleared, or its draws are followed from the first:
 *    what opaque rectangles have covered is known, and a draw that blends must stay inside it. Outside it nothing was drawn, and
 *    nothing is put back. Its other attachments (CoreAnimation's second one, for its shapes) must be cleared by the pass and not
 *    written by those draws.
 *  - The first uses of a picture are checked on the phone: the draws are drawn as well, and strips of both read back. A single
 *    different pixel, and it is off for the rest of the boot (four checks at most, thirty seconds apart).
 *
 * air66: such a pass whose first draws cover everything does not load the old picture first, whether anything is kept or not.
 *
 * air75 (2026-12-24): the fills that begin such a pass become its clear. The lines of air71 on the phone: the passes of the screen in heavy
 * frames begin with five fills one over the other, each of the whole screen and opaque (black behind black: iOS's layers behind the
 * home screen); of the ten to twelve screens such a frame draws, up to five. A picture that hides nothing the GPU can see it draws
 * in full, at blending's price, since CoreAnimation asks for source-over; a clear costs a tile nothing. So: a draw at the start of
 * the pass that is a plain fill (its shaders hand the vertices' colour through as it is, looked up in their code), of one colour,
 * opaque, over every pixel of the target, is not drawn; the next draw begins the pass, cleared to that colour. If nothing follows,
 * the fill is drawn after all. Off: "air_wipe=0", or the token "nowipe".
 *
 * Off with "air_keep=0" in /var/sweet/air.args or the abtest token "nokeep"; "air_keepcheck=0": no checks. In the window server
 * only. It says "air65" lines in sweetair.log.
 */

#if SWEET_KEEP_PART == 1

/* What a stage loads, from the shader as the driver gets it (make_stage_cso_remap; under the library's lock) */
struct sweet_keep_stage {
   uint32_t halves[16][8];  /* of constant buffers 0 to 15: which of their first 256 halves of a word */
   uint16_t exact;          /* ... and of which of them that is all it loads */
   bool leaves_out;         /* it may leave pixels out, or write their depth (a vertex stage: clip away what it draws) */
   bool reads_target, writes_target, vertex_id;
   bool texels;             /* it asks for a picture's size, or its texels by number (air67) */
   uint32_t hands_on;       /* a vertex stage: which of its outputs are attribute 3, CoreAnimation's colour, as it is (air75) */
   uint32_t shows;          /* a fragment stage: the one input that is all it writes, as it is (a bit), or 0 */
};

static struct sweet_keep_stage sweet_keep_last;

/* one count for all: a texture's, a pipeline's or a sampler's number, and each write into a texture */
static uint64_t sweet_keep_counter;

static uint64_t
sweet_keep_next(void)
{
   return __atomic_add_fetch(&sweet_keep_counter, 1, __ATOMIC_RELAXED);
}

/* the input that component c of an output is, as it is; -1: something is done with it */
static int
sweet_keep_origin(nir_scalar s, unsigned c)
{
   for (unsigned step = 0; step < 8; step++) {
      s = nir_scalar_chase_movs(s);
      if (!nir_scalar_is_alu(s))
         break;

      const nir_op op = nir_scalar_alu_op(s);

      if (op == nir_op_f2f16 || op == nir_op_f2f32 || op == nir_op_f2fmp || op == nir_op_fsat) {
         s = nir_scalar_chase_alu_src(s, 0);
      } else if (op == nir_op_fmul) {
         const nir_scalar a = nir_scalar_chase_alu_src(s, 0), b = nir_scalar_chase_alu_src(s, 1);

         if (nir_scalar_is_const(b) && nir_scalar_as_float(b) == 1.0)
            s = a;
         else if (nir_scalar_is_const(a) && nir_scalar_as_float(a) == 1.0)
            s = b;
         else
            return -1;
      } else {
         return -1;
      }
   }
   if (!nir_scalar_is_intrinsic(s))
      return -1;

   nir_intrinsic_instr *in = nir_instr_as_intrinsic(s.def->parent_instr);

   if (in->intrinsic != nir_intrinsic_load_input && in->intrinsic != nir_intrinsic_load_interpolated_input)
      return -1;

   const nir_src *offset = nir_get_io_offset_src(in);

   if (offset == NULL || !nir_src_is_const(*offset) || nir_src_as_uint(*offset) != 0 || nir_intrinsic_component(in) + s.comp != c)
      return -1;
   return (int)nir_intrinsic_io_semantics(in).location;
}

/* what a stage hands on as it is (air75) */
static void
sweet_keep_hands_on(struct sweet_keep_stage *s, nir_shader *nir)
{
   unsigned writes = 0;

   s->hands_on = s->shows = 0;
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;

            nir_intrinsic_instr *out = nir_instr_as_intrinsic(instr);

            if (out->intrinsic != nir_intrinsic_store_output)
               continue;

            const unsigned to = nir_intrinsic_io_semantics(out).location;
            const bool whole = nir_intrinsic_write_mask(out) == 0xf && nir_intrinsic_component(out) == 0 && out->src[0].ssa->num_components == 4;
            int from = -1;

            for (unsigned c = 0; whole && c < 4; c++) {
               const int one = sweet_keep_origin(nir_get_scalar(out->src[0].ssa, c), c);

               if (one < 0 || (c > 0 && one != from)) {
                  from = -1;
                  break;
               }
               from = one;
            }
            if (nir->info.stage == MESA_SHADER_VERTEX) {
               if (to < VARYING_SLOT_VAR0 || to >= VARYING_SLOT_VAR0 + 32)
                  continue;
               if (from == VERT_ATTRIB_GENERIC0 + 3 && !(writes & (1u << (to - VARYING_SLOT_VAR0))))
                  s->hands_on |= 1u << (to - VARYING_SLOT_VAR0);
               else
                  s->hands_on &= ~(1u << (to - VARYING_SLOT_VAR0));
               writes |= 1u << (to - VARYING_SLOT_VAR0);
            } else {
               if (from >= VARYING_SLOT_VAR0 && from < VARYING_SLOT_VAR0 + 32 && writes == 0 &&
                   (to == FRAG_RESULT_DATA0 || to == FRAG_RESULT_COLOR))
                  s->shows = 1u << (from - VARYING_SLOT_VAR0);
               else
                  s->shows = 0;
               writes = 1;
            }
         }
      }
   }
}

static void
sweet_keep_look(nir_shader *nir)
{
   struct sweet_keep_stage *s = &sweet_keep_last;
   uint32_t unknown = 0;
   /* (in a copy with its sums done: the frontend leaves "1 << 2" for an offset where it had nothing to specialise) */
   nir_shader *copy = nir_shader_clone(NULL, nir);
   bool progress = copy != NULL;

   memset(s, 0, sizeof(*s));
   for (unsigned round = 0; progress && round < 4; round++) {
      progress = false;
      NIR_PASS(progress, copy, nir_opt_constant_folding);
      NIR_PASS(progress, copy, nir_copy_prop);
      NIR_PASS(progress, copy, nir_opt_dce);
   }
   nir_foreach_function_impl(impl, copy != NULL ? copy : nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type == nir_instr_type_tex) {
               const nir_tex_instr *t = nir_instr_as_tex(instr);

               s->texels |= t->op == nir_texop_txf || t->op == nir_texop_txf_ms || t->op == nir_texop_txs || t->op == nir_texop_query_levels ||
                            t->sampler_dim == GLSL_SAMPLER_DIM_RECT;
            }
            if (instr->type != nir_instr_type_intrinsic)
               continue;

            nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);

            switch (in->intrinsic) {
            case nir_intrinsic_load_ubo: {
               if (!nir_src_is_const(in->src[0])) {
                  unknown = ~0u;
                  break;
               }

               const uint64_t ubo = nir_src_as_uint(in->src[0]);

               if (ubo >= 16)
                  break;
               if (!nir_src_is_const(in->src[1])) {
                  unknown |= 1u << ubo;
                  break;
               }

               const uint64_t from = nir_src_as_uint(in->src[1]);
               const uint64_t to = from + in->def.num_components * in->def.bit_size / 8 - 1;

               if (to >= 128 * 4) {
                  unknown |= 1u << ubo;
                  break;
               }
               /* (halves: beside CoreAnimation's own there is whatever was there, new in every frame; air67) */
               for (uint64_t w = from / 2; w <= to / 2; w++)
                  s->halves[ubo][w / 32] |= 1u << (w % 32);
               break;
            }
            case nir_intrinsic_load_ubo_vec4:
               unknown = ~0u;
               break;
            case nir_intrinsic_demote:
            case nir_intrinsic_demote_if:
            case nir_intrinsic_terminate:
            case nir_intrinsic_terminate_if:
               s->leaves_out = true;
               break;
            case nir_intrinsic_load_vertex_id:
            case nir_intrinsic_load_vertex_id_zero_base:
            case nir_intrinsic_load_first_vertex:
            case nir_intrinsic_load_base_vertex:
            case nir_intrinsic_load_instance_id:
            case nir_intrinsic_load_base_instance:
               s->vertex_id = true;
               break;
            case nir_intrinsic_load_output:
               s->reads_target = true;
               break;
            case nir_intrinsic_load_deref: {
               const nir_variable *var = nir_intrinsic_get_var(in, 0);

               if (var == NULL || var->data.mode == nir_var_shader_out)
                  s->reads_target = true;
               break;
            }
            default:
               break;
            }
         }
      }
   }
   s->exact = (uint16_t)~unknown;
   sweet_keep_hands_on(s, copy != NULL ? copy : nir);
   ralloc_free(copy);
   if (nir->info.stage == MESA_SHADER_VERTEX) {
      s->leaves_out |= (nir->info.outputs_written & (VARYING_BIT_CLIP_DIST0 | VARYING_BIT_CLIP_DIST1 | VARYING_BIT_CULL_DIST0 |
                                                     VARYING_BIT_CULL_DIST1 | VARYING_BIT_VIEWPORT | VARYING_BIT_LAYER)) != 0;
   } else {
      s->reads_target |= nir->info.outputs_read != 0;
      s->leaves_out |= nir->info.fs.uses_discard ||
                       (nir->info.outputs_written & (BITFIELD64_BIT(FRAG_RESULT_DEPTH) | BITFIELD64_BIT(FRAG_RESULT_STENCIL) |
                                                     BITFIELD64_BIT(FRAG_RESULT_SAMPLE_MASK))) != 0;
      s->writes_target = (nir->info.outputs_written & (BITFIELD64_BIT(FRAG_RESULT_DATA0) | BITFIELD64_BIT(FRAG_RESULT_COLOR))) != 0;
   }
}

/* (part 2) before anything but a draw uses the context: what is held is drawn, and the pass is over */
static void sweet_keep_stops(void);
/* (part 2) before `thing`, a texture, a buffer, a pipeline or a sampler, changes or goes */
static void sweet_keep_touches(const void *thing);
static void sweet_keep_forgets(const struct rwa_device *device);
/* (sweet_air_sharp.h, air67) the same two for the backdrop at full size */
static void sweet_sharp_touches(const void *thing);
static void sweet_sharp_forgets(const struct rwa_device *device);
/* (sweet_air_frame.h, air71) a command buffer ends */
static void sweet_frame_ends(void);

#else /* part 2 */

#ifndef KEEP_SCREEN
#define KEEP_SCREEN 300000          /* pixels of the smallest target looked at */
#endif
#define KEEP_DRAWS 96               /* of a pass, compared */
#define KEEP_BYTES (160 * 1024)     /* all that they load */
#define KEEP_ONE 12288              /* one of them: one whose data takes more ends the comparison */
#define KEEP_SEEN 8                 /* passes before, by how they begin */
#define KEEP_KEPT 5                 /* pictures */
#define KEEP_SLOTS 32               /* of each table of a draw that is held */
#define KEEP_FIRST 16               /* draws noted of a pass never seen */
#define KEEP_COVER 4                /* draws a pass may take to cover its target, held meanwhile */
#define KEEP_WORTH 0.6f             /* screens of drawing that a picture must spare beyond the drawing back of its own area */
#define KEEP_WAIT 6                 /* passes looked at between the making of two pictures */
#ifndef KEEP_CHECKS
#define KEEP_CHECKS 4
#endif
#define KEEP_SEC UINT64_C(1000000000)
#define KEEP_RECTS 12

enum { KEEP_HEAD = 1, KEEP_TEXTURE, KEEP_SAMPLER, KEEP_CONSTANTS, KEEP_VERTICES, KEEP_INDICES };

/* one thing a draw loads: this, then its bytes, padded to 8 */
struct keep_chunk {
   uint8_t part, stage;
   uint16_t slot;
   uint32_t len;
};

struct keep_head {
   uint64_t pipeline;
   uint32_t primitive, count, indexed, has, cleared, low;
   float viewport[4], depth_range[2];
   uint32_t scissor[4];
   float clear[8][4];
};

struct keep_rect {
   int x0, y0, x1, y1;              /* pixels, the ends not in it */
};

/* the leading draws of a pass as bytes, and what they cover */
struct keep_run {
   uint32_t w, h, format, colors;
   unsigned draws;
   bool more;                       /* the pass went on, but no more of it was noted */
   uint32_t at;                     /* bytes used */
   uint32_t end[KEEP_DRAWS];        /* where each draw's bytes end */
   float layers[KEEP_DRAWS];        /* screens drawn by the draws up to and with this one */
   uint8_t covered[KEEP_DRAWS];     /* how many of `rect` they cover */
   struct keep_rect rect[KEEP_RECTS];   /* what they cover, none over another */
   uint64_t used;
   uint8_t bytes[KEEP_BYTES] __attribute__((aligned(8)));
};

struct keep_picture {
   struct keep_run run;             /* the draws it shows (none: free) */
   struct rwa_texture *texture;     /* NULL: wanted, not drawn yet */
   bool checked;
};

/* a draw held back, with everything the caller's struct only points at */
struct keep_held {
   struct rwa_render *render;
   struct rwa_draw draw;
   struct rwa_texture *color[8];
   unsigned color_level[8], scissor[4];
   float clear_color[4], viewport[4], depth_range[2];
   struct rwa_buffer *vertex_buffers[KEEP_SLOTS], *fragment_buffers[KEEP_SLOTS];
   struct rwa_texture *vertex_textures[KEEP_SLOTS], *fragment_textures[KEEP_SLOTS];
   struct rwa_sampler *vertex_samplers[KEEP_SLOTS], *fragment_samplers[KEEP_SLOTS];
   struct rwa_vertex_stream streams[KEEP_SLOTS];
   struct rwa_buffer_bind vertex_table[KEEP_SLOTS], fragment_table[KEEP_SLOTS];
};

static struct {
   int on;                          /* 0 not asked yet, 1 on, -1 off */
   bool checks, busy;
   struct rwa_device *device;

   /* the pass being drawn */
   bool open;                       /* one is */
   bool looking;                    /* ... its draws are noted */
   bool settled;                    /* ... nothing is held any more: its draws are drawn as they come */
   unsigned colors, draws;
   const struct rwa_texture *color[8], *depth;
   uint32_t seen_agree, kept_agree; /* those whose draws have all been these so far */
   int best;                        /* the picture that shows the most of them, or -1 */
   int like;                        /* the pass before that began most like this one, or -1 */
   unsigned same, enough;           /* leading draws `like` had too; how many are to be noted */
   unsigned holding;                /* draws held, from the pass's first */
   struct keep_rect open_rect[KEEP_RECTS];   /* what nothing has covered yet */
   unsigned open_rects;
   struct keep_held held[KEEP_DRAWS];
   struct keep_run now;

   /* air75: the fills it began with, all hidden or its clear by now */
   bool wipes, wiped;               /* allowed; there were some, and `wipe` is the last, not drawn */
   struct keep_held wipe;
   uint32_t wipe_mask;              /* what the pass clears itself, and to what; the first attachment: to the fill's colour */
   float wipe_clear[8][4];

   uint8_t raw[KEEP_ONE + 64] __attribute__((aligned(64)));   /* (buffers are uncached for the processor: read once, in one go) */

   struct keep_run seen[KEEP_SEEN];
   struct keep_picture kept[KEEP_KEPT];
   uint64_t passes, made_at;

   /* the quad that draws a picture back */
   void *vs, *fs, *blend, *dsa, *rast, *rast_scissor, *velem;
   void *sampler;                   /* air69: in place of the default, for a stage of sweet_air_sharp.h */
   struct pipe_resource *vbuf;
   bool no_quad;

   /* said */
   uint64_t said_at, checked_at, ns;
   unsigned n_passes, n_painted, n_made, n_after_all, n_draws, n_spared, n_noload, n_let_go, n_wiped, n_wiped_passes;
   float layers_spared;
   unsigned checks_done, ends_said, ends_said_all, failed;
} keep;                              /* (zeroes until it is asked whether it is on: 2.7 MB) */

static void keep_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
keep_say(const char *fmt, ...)
{
   extern void sweet_air_line(const char *text, size_t len);
   char line[600];
   va_list ap;

   va_start(ap, fmt);
   const int n = vsnprintf(line, sizeof(line), fmt, ap);
   va_end(ap);
   if (n > 0)
      sweet_air_line(line, (size_t)MIN2(n, (int)sizeof(line) - 1));
}

static bool
keep_is_on(struct rwa_device *device)
{
   if (keep.on == 0) {
      const char *phase = getenv("SWEET_AB_PHASE");
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
         fclose(f);
      }
      keep.on = strstr(text, "air_keep=0") != NULL || (phase != NULL && strstr(phase, "nokeep") != NULL) ? -1 : 1;
#ifdef SWEET_IOS
      if (strncmp(getprogname(), "backboardd", 10) != 0)
         keep.on = -1;
#endif
      keep.checks = strstr(text, "air_keepcheck=0") == NULL;
      keep.wipes = strstr(text, "air_wipe=0") == NULL && (phase == NULL || strstr(phase, "nowipe") == NULL);
      keep.best = keep.like = -1;
      keep.device = device;
      keep_say("air65: what has not changed on the screen is %s", keep.on > 0 ? "kept and not drawn again" : "drawn again, as before");
   }
   return keep.on > 0 && keep.device == device;
}

/* whether the pass that this draw begins clears its attachment i */
static bool
keep_clears(const struct rwa_draw *draw, unsigned i)
{
   return draw->sweet_clear_mask != 0 ? (draw->sweet_clear_mask & (1u << i)) != 0 : draw->clear_color != NULL;
}

/* ---- what a draw loads, as bytes ---- */

static void *
keep_put(struct keep_run *run, uint32_t from, unsigned part, unsigned stage, unsigned slot, size_t len)
{
   const size_t padded = ALIGN_POT(len, 8), whole = sizeof(struct keep_chunk) + padded;

   if (len > KEEP_ONE || run->at + whole > KEEP_BYTES || run->at + whole - from > KEEP_ONE)
      return NULL;

   struct keep_chunk *c = (struct keep_chunk *)(run->bytes + run->at);

   *c = (struct keep_chunk){ .part = part, .stage = stage, .slot = slot, .len = (uint32_t)len };
   if (padded != len)
      memset((uint8_t *)(c + 1) + padded - 8, 0, 8);
   run->at += (uint32_t)whole;
   return c + 1;
}

/* what the noted bytes say of where a draw is */
struct keep_shape {
   bool has_matrix;
   float matrix[16];                /* CoreAnimation's vertex stages: constant buffer 2 */
   const uint8_t *indices;          /* 16 bits each, from the lowest */
   const uint8_t *vertices;         /* of the stream with the position */
   unsigned vertex_count, each;     /* ... how many and how large */
   int position, position_floats;   /* ... attribute 0 in one */
   int colour;                      /* ... and attribute 3, four halves; -1: not there */
};

static const char *const keep_too_much = "too much to compare";

static const char *
keep_note_stage(struct keep_run *run, uint32_t from, unsigned stage, const struct air_shader_info *info,
                const struct sweet_keep_stage *loads, const struct rwa_bindings *bound, const struct rwa_buffer_bind *table,
                unsigned table_count, struct keep_shape *shape)
{
   for (unsigned i = 0; i < info->num_resources; i++) {
      const struct air_resource *r = &info->resources[i];

      if (r->unused)
         continue;
      if (r->argbuf_set != ~0u)
         return "an argument buffer";
      switch (r->kind) {
      case AIR_RESOURCE_CONSTANT_BUFFER: {
         const struct rwa_buffer *b = r->index < bound->buffer_count ? bound->buffers[r->index] : NULL;
         const size_t offset = table != NULL && r->index < table_count && table[r->index].buffer != NULL ? table[r->index].offset : 0;

         if (b == NULL) {
            if (keep_put(run, from, KEEP_CONSTANTS, stage, r->index, 0) == NULL)
               return keep_too_much;
            break;
         }
         if (b->map == NULL || b->sweet_gpu_writes)
            return "constants the processor does not see";

         /* as many as bind_stage hands over */
         const size_t left = b->size - MIN2(b->size, offset);
         size_t want = r->size && r->size <= left ? r->size : left;

         if (r->reads && r->reads < want)
            want = r->reads;

         const bool exact = r->index < 16 && (loads->exact & (1u << r->index)) != 0;
         unsigned halves = 0, last = 0;

         if (exact) {
            for (unsigned w = 0; w < 8; w++) {
               halves += util_bitcount(loads->halves[r->index][w]);
               if (loads->halves[r->index][w])
                  last = 32 * w + util_last_bit(loads->halves[r->index][w]);
            }
            if ((size_t)last * 2 > left)
               return "constants past their buffer";
            want = (size_t)last * 2;
         }
         if (want > KEEP_ONE)
            return keep_too_much;
         memcpy(keep.raw, (const uint8_t *)b->map + offset, want);

         uint8_t *to = keep_put(run, from, KEEP_CONSTANTS, stage, r->index, exact ? (size_t)halves * 2 : want);

         if (to == NULL)
            return keep_too_much;
         if (!exact) {
            memcpy(to, keep.raw, want);
         } else {
            for (unsigned w = 0; w < last; w++) {
               if (loads->halves[r->index][w / 32] & (1u << (w % 32))) {
                  memcpy(to, keep.raw + 2 * w, 2);
                  to += 2;
               }
            }
         }
         if (stage == PIPE_SHADER_VERTEX && r->index == 2 && want >= sizeof(shape->matrix)) {
            memcpy(shape->matrix, keep.raw, sizeof(shape->matrix));
            shape->has_matrix = true;
         }
         break;
      }
      case AIR_RESOURCE_TEXTURE: {
         const struct rwa_texture *t = r->index < bound->texture_count ? bound->textures[r->index] : NULL;

         if (t != NULL && t->sweet_air44_id != 0)
            return "a surface another process may write";
         for (unsigned k = 0; k < keep.colors; k++) {
            if (t != NULL && t == keep.color[k])
               return "its own target";
         }

         uint64_t *to = keep_put(run, from, KEEP_TEXTURE, stage, r->index, 2 * sizeof(uint64_t));

         if (to == NULL)
            return keep_too_much;
         to[0] = t != NULL ? t->sweet_number : 0;
         to[1] = t != NULL ? __atomic_load_n(&t->sweet_written, __ATOMIC_RELAXED) : 0;
         break;
      }
      case AIR_RESOURCE_SAMPLER: {
         const struct rwa_sampler *s = !r->inline_sampler && r->index < bound->sampler_count ? bound->samplers[r->index] : NULL;
         uint64_t *to = keep_put(run, from, KEEP_SAMPLER, stage, r->index, sizeof(uint64_t));

         if (to == NULL)
            return keep_too_much;
         to[0] = s != NULL ? s->sweet_number : 0;
         break;
      }
      default:
         return "a buffer or a picture its shader may write";
      }
   }
   return NULL;
}

/* the vertices the draw fetches, only the attributes its shader has, and its indices from the lowest */
static const char *
keep_note_vertices(struct keep_run *run, uint32_t from, const struct rwa_render *render, const struct rwa_draw *draw,
                   struct keep_shape *shape, int64_t *lowest)
{
   const struct rwa_vertex_state *vst = &render->vstate;
   int64_t low = draw->vertex_start, high = (int64_t)draw->vertex_start + draw->vertex_count - 1;

   if (draw->index_buffer != NULL) {
      const struct rwa_buffer *b = draw->index_buffer;
      const unsigned size = draw->index_type == 0 ? 2 : 4;
      const size_t bytes = (size_t)draw->vertex_count * size;

      if (draw->index_type > 1 || b->map == NULL || b->sweet_gpu_writes || draw->index_buffer_offset > b->size ||
          bytes > b->size - draw->index_buffer_offset)
         return "indices the processor does not see";
      if (bytes > KEEP_ONE)
         return keep_too_much;

      uint16_t *to = keep_put(run, from, KEEP_INDICES, 0, 0, (size_t)draw->vertex_count * 2);
      uint32_t least = ~0u, most = 0;

      if (to == NULL)
         return keep_too_much;
      memcpy(keep.raw, (const uint8_t *)b->map + draw->index_buffer_offset, bytes);
      for (unsigned i = 0; i < draw->vertex_count; i++) {
         const uint32_t v = size == 2 ? ((const uint16_t *)keep.raw)[i] : ((const uint32_t *)keep.raw)[i];

         least = MIN2(least, v);
         most = MAX2(most, v);
      }
      if (most - least > 0xffff)
         return keep_too_much;
      for (unsigned i = 0; i < draw->vertex_count; i++)
         to[i] = (uint16_t)((size == 2 ? ((const uint16_t *)keep.raw)[i] : ((const uint32_t *)keep.raw)[i]) - least);
      shape->indices = (const uint8_t *)to;
      low = (int64_t)least + draw->base_vertex;
      high = (int64_t)most + draw->base_vertex;
   }
   if (low < 0 || high - low >= KEEP_ONE)
      return keep_too_much;
   *lowest = low;

   const unsigned count = (unsigned)(high - low + 1);

   for (unsigned k = 0; k < RWA_MAX_VERTEX_BUFFERS; k++) {
      if (!(vst->stream_mask & (1u << k)))
         continue;

      const struct rwa_vertex_stream *s = k < draw->vertex_stream_count && draw->vertex_streams ? &draw->vertex_streams[k] : NULL;
      const unsigned stride = vst->stride[k];
      unsigned each = 0, offset[16], size[16], in[16], n = 0;

      if (s == NULL || s->buffer == NULL || s->buffer->map == NULL || s->buffer->sweet_gpu_writes || !(vst->per_vertex & (1u << k)))
         return "vertices the processor does not see";
      for (unsigned e = 0; e < vst->count; e++) {
         if (vst->element[e].vertex_buffer_index != k)
            continue;

         const enum pipe_format format = vst->element[e].src_format;

         offset[n] = vst->element[e].src_offset;
         size[n] = util_format_get_blocksize(format);
         in[n] = each;
         if (vst->attribute[e] == 0 && (format == PIPE_FORMAT_R32G32_FLOAT || format == PIPE_FORMAT_R32G32B32_FLOAT ||
                                        format == PIPE_FORMAT_R32G32B32A32_FLOAT)) {
            shape->position = (int)each;
            shape->position_floats = (int)size[n] / 4;
         }
         if (vst->attribute[e] == 3 && format == PIPE_FORMAT_R16G16B16A16_FLOAT)
            shape->colour = (int)each;
         each += size[n++];
      }

      const uint64_t begin = s->offset + (uint64_t)stride * (uint64_t)low;
      const uint64_t end = begin + (uint64_t)stride * (count - 1) + vst->bytes[k];

      if (end > s->buffer->size)
         return "vertices past their buffer";
      if (end - begin > KEEP_ONE)
         return keep_too_much;

      uint8_t *to = keep_put(run, from, KEEP_VERTICES, 0, k, (size_t)count * each);

      if (to == NULL)
         return keep_too_much;
      memcpy(keep.raw, (const uint8_t *)s->buffer->map + begin, (size_t)(end - begin));
      for (unsigned v = 0; v < count; v++) {
         for (unsigned e = 0; e < n; e++)
            memcpy(to + (size_t)v * each + in[e], keep.raw + (size_t)v * stride + offset[e], size[e]);
      }
      if (shape->position >= 0 && shape->vertices == NULL) {
         shape->vertices = to;
         shape->vertex_count = count;
         shape->each = each;
      } else if (shape->colour >= 0 && shape->vertices != to) {
         shape->colour = -1;        /* (in another stream than the position: not looked at) */
      }
   }
   return NULL;
}

/* the draw's bytes put after those of the draws before it; NULL, or why it cannot be compared (nothing is noted then) */
static const char *
keep_note(struct keep_run *run, const struct rwa_render *render, const struct rwa_draw *draw, struct keep_shape *shape)
{
   const uint32_t from = run->at;
   int64_t low = 0;
   struct keep_head *head;

   memset(shape, 0, sizeof(*shape));
   shape->position = shape->colour = -1;
   if (render->generated_vertex || render->vstate.count == 0)
      return "a vertex stage without vertices of its own";
   if (draw->vertex_count == 0 || draw->instance_count > 1 || draw->base_instance != 0)
      return "more than one instance";
   if (draw->depth_stencil != NULL)
      return "a depth or stencil state";
   if (render->shape.color_blend_count < render->shape.color_count || render->shape.color_count != draw->color_count)
      return "a pipeline that does not say what it writes";
   for (unsigned i = 1; i < render->shape.color_count; i++) {
      if (render->shape.color_blend[i].write_mask & 0xf)
         return "it writes the second attachment";
   }

   head = keep_put(run, from, KEEP_HEAD, 0, 0, sizeof(*head));
   if (head == NULL)
      return keep_too_much;
   memset(head, 0, sizeof(*head));
   head->pipeline = render->sweet_number;
   head->primitive = draw->primitive;
   head->count = draw->vertex_count;
   head->indexed = draw->index_buffer != NULL;
   head->cleared = draw->sweet_clear_mask;
   if (draw->sweet_clear_mask != 0)
      memcpy(head->clear, draw->sweet_clear, sizeof(head->clear));
   if (draw->clear_color != NULL && draw->sweet_clear_mask == 0) {
      head->has |= 8;
      memcpy(head->clear[0], draw->clear_color, sizeof(head->clear[0]));
   }
   if (draw->viewport != NULL) {
      head->has |= 1;
      memcpy(head->viewport, draw->viewport, sizeof(head->viewport));
   }
   if (draw->scissor != NULL) {
      head->has |= 2;
      memcpy(head->scissor, draw->scissor, sizeof(head->scissor));
   }
   if (draw->depth_range != NULL) {
      head->has |= 4;
      memcpy(head->depth_range, draw->depth_range, sizeof(head->depth_range));
   }

   const char *no = keep_note_stage(run, from, PIPE_SHADER_FRAGMENT, &render->finfo, &render->sweet_loads[0], &draw->fragment,
                                    draw->fragment_buffer_table, draw->fragment_buffer_table_count, shape);

   if (no == NULL)
      no = keep_note_stage(run, from, PIPE_SHADER_VERTEX, &render->vinfo, &render->sweet_loads[1], &draw->vertex,
                           draw->vertex_buffer_table, draw->vertex_buffer_table_count, shape);
   if (no == NULL)
      no = keep_note_vertices(run, from, render, draw, shape, &low);
   /* (where in its buffers a draw begins is not what it draws, unless the shader asks) */
   if (render->sweet_loads[1].vertex_id)
      head->low = (uint32_t)low;
   if (no != NULL)
      run->at = from;
   return no;
}

/* ---- what a draw covers ---- */

/* vertex i of the draw in pixels of the target, and its depth; false: not in front, or not known */
static bool
keep_vertex(const struct keep_run *run, const struct rwa_draw *draw, const struct keep_shape *shape, unsigned i, float out[3])
{
   const float *m = shape->matrix;
   const unsigned v = shape->indices != NULL ? ((const uint16_t *)shape->indices)[i] : i;
   float p[4] = { 0, 0, 0, 1 }, c[4];

   if (v >= shape->vertex_count)
      return false;
   memcpy(p, shape->vertices + (size_t)v * shape->each + shape->position, (size_t)shape->position_floats * 4);
   for (unsigned k = 0; k < 4; k++) {
      c[k] = m[k] * p[0] + m[4 + k] * p[1] + m[12 + k] * p[3];
      if (shape->position_floats > 2)
         c[k] += m[8 + k] * p[2];
   }
   if (!(c[3] > 1e-6f))
      return false;

   const float x = c[0] / c[3], y = c[1] / c[3];
   const float vx = draw->viewport ? draw->viewport[0] : 0, vy = draw->viewport ? draw->viewport[1] : 0;
   const float vw = draw->viewport ? draw->viewport[2] : (float)run->w, vh = draw->viewport ? draw->viewport[3] : (float)run->h;

   out[0] = vx + (x + 1.0f) * 0.5f * vw;
   out[1] = vy + (1.0f - y) * 0.5f * vh;
   out[2] = c[2] / c[3];
   return out[0] > -1e6f && out[0] < 1e6f && out[1] > -1e6f && out[1] < 1e6f;
}

static bool
keep_meets(const struct keep_rect *a, const struct keep_rect *b, struct keep_rect *both)
{
   *both = (struct keep_rect){ MAX2(a->x0, b->x0), MAX2(a->y0, b->y0), MIN2(a->x1, b->x1), MIN2(a->y1, b->y1) };
   return both->x0 < both->x1 && both->y0 < both->y1;
}

/* an opaque rectangle: what it covers of the open parts goes to the run's covered ones; false: too many pieces, nothing done */
static bool
keep_cover(struct keep_run *run, const struct keep_rect *r)
{
   struct keep_rect left[4 * KEEP_RECTS], piece[KEEP_RECTS];
   unsigned lefts = 0, pieces = 0;
   const unsigned covered = run->covered[run->draws];

   for (unsigned i = 0; i < keep.open_rects; i++) {
      const struct keep_rect *o = &keep.open_rect[i];
      struct keep_rect in;

      if (!keep_meets(o, r, &in)) {
         left[lefts++] = *o;
         continue;
      }
      piece[pieces++] = in;
      if (o->y0 < in.y0)
         left[lefts++] = (struct keep_rect){ o->x0, o->y0, o->x1, in.y0 };
      if (in.y1 < o->y1)
         left[lefts++] = (struct keep_rect){ o->x0, in.y1, o->x1, o->y1 };
      if (o->x0 < in.x0)
         left[lefts++] = (struct keep_rect){ o->x0, in.y0, in.x0, in.y1 };
      if (in.x1 < o->x1)
         left[lefts++] = (struct keep_rect){ in.x1, in.y0, o->x1, in.y1 };
   }
   if (lefts > KEEP_RECTS || covered + pieces > KEEP_RECTS)
      return false;
   memcpy(keep.open_rect, left, lefts * sizeof(left[0]));
   keep.open_rects = lefts;
   memcpy(run->rect + covered, piece, pieces * sizeof(piece[0]));
   run->covered[run->draws] = (uint8_t)(covered + pieces);
   return true;
}

/* CoreAnimation's plain fill: its colour is the vertices' (label "PBGRAXm_A2Xhf", no "_T" for a function, no "_I" for a picture) */
static bool
keep_is_fill(const char *label)
{
   const char *p = strstr(label, "Xm_A");

   return p != NULL && p[4] >= '1' && p[4] <= '9' && strcmp(p + 5, "Xhf") == 0;
}

/* whether each pixel the draw writes is what it draws alone, whatever was there */
static bool
keep_is_opaque(const struct rwa_render *render, const struct keep_shape *shape)
{
   const struct rwa_color_blend *b = &render->shape.color_blend[0];
   const struct sweet_keep_stage *f = &render->sweet_loads[0];

   if ((b->write_mask & 0xf) != 0xf || f->leaves_out || f->reads_target || !f->writes_target || render->sweet_loads[1].leaves_out)
      return false;
   if (!b->blending_enabled)
      return true;
   /* source-over (the Metal side gives it to CoreAnimation's own "copy" pipelines too) of a colour whose alpha is 1 */
   if (b->rgb_blend_operation != 0 || b->alpha_blend_operation != 0 || b->source_rgb_blend_factor != 1 ||
       b->source_alpha_blend_factor != 1 || b->destination_rgb_blend_factor != 5 || b->destination_alpha_blend_factor != 5 ||
       !keep_is_fill(render->sweet_label) || shape->colour < 0 || shape->vertices == NULL)
      return false;
   for (unsigned v = 0; v < shape->vertex_count; v++) {
      uint16_t alpha;

      memcpy(&alpha, shape->vertices + (size_t)v * shape->each + shape->colour + 6, 2);
      if (alpha != 0x3c00)
         return false;
   }
   return true;
}

/*
 * The draw, already noted, followed over the target: how many screens it draws (into *layers) and what it covers. false: it
 * needs what the pass found in its target, or may.
 */
static bool
keep_follow(struct keep_run *run, const struct rwa_render *render, const struct rwa_draw *draw, const struct keep_shape *shape,
            float *layers)
{
   const char *entry = render->vinfo.entry_point;
   const float w = (float)run->w, h = (float)run->h, e = 0.07f;   /* (the GPU rounds a vertex to 1/16 pixel) */
   const unsigned n = draw->vertex_count;
   struct keep_rect clip = { 0, 0, (int)run->w, (int)run->h };

   *layers = 0;
   if (run->draws != 0)             /* (the first: as keep_begins left it) */
      run->covered[run->draws] = run->covered[run->draws - 1];
   if (draw->scissor != NULL) {
      const struct keep_rect s = { (int)MIN2(draw->scissor[0], run->w), (int)MIN2(draw->scissor[1], run->h),
                                   (int)MIN2((uint64_t)draw->scissor[0] + draw->scissor[2], run->w),
                                   (int)MIN2((uint64_t)draw->scissor[1] + draw->scissor[3], run->h) };

      if (!keep_meets(&clip, &s, &clip))
         return true;               /* it draws nothing */
   }

   const bool known = shape->has_matrix && shape->vertices != NULL && shape->position >= 0 && entry != NULL &&
                      strncmp(entry, "fixed_vert_lph", 14) == 0;
   const bool opaque = keep_is_opaque(render, shape);
   struct keep_rect box = clip;     /* every pixel it may write */
   float area = 0, lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
   bool whole = known;              /* all of its vertices are where they are said to be */

   if (known) {
      float p[3][3] = { { 0 } };

      for (unsigned i = 0; i < n && whole; i++) {
         float xy[3];

         whole = keep_vertex(run, draw, shape, i, xy);
         if (!whole)
            break;
         for (unsigned k = 0; k < 2; k++) {
            lo[k] = MIN2(lo[k], xy[k]);
            hi[k] = MAX2(hi[k], xy[k]);
         }
         if (draw->primitive == 4) {
            memmove(p[0], p[1], 2 * sizeof(p[0]));
            memcpy(p[2], xy, sizeof(xy));
         } else {
            memcpy(p[i % 3], xy, sizeof(xy));
         }
         if (draw->primitive == 4 ? i >= 2 : draw->primitive == 3 && i % 3 == 2)
            area += fabsf((p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1])) * 0.5f;
      }
      if (whole) {
         const float wide = draw->primitive < 3 ? 2.0f : 0.0f;   /* (points and lines are wider than their vertices) */
         const struct keep_rect b = { (int)ceilf(MAX2(lo[0] - wide, -1.0f) - 0.5f - e), (int)ceilf(MAX2(lo[1] - wide, -1.0f) - 0.5f - e),
                                      (int)ceilf(MIN2(hi[0] + wide, w + 1.0f) - 0.5f + e),
                                      (int)ceilf(MIN2(hi[1] + wide, h + 1.0f) - 0.5f + e) };

         if (!keep_meets(&clip, &b, &box))
            return true;            /* outside of it all */
         *layers = MIN2(area, (float)(box.x1 - box.x0) * (float)(box.y1 - box.y0)) / (w * h);
      }
   }
   if (!whole)
      *layers = (float)(box.x1 - box.x0) * (float)(box.y1 - box.y0) / (w * h);

   bool inside = true;              /* nothing it may write is open */

   for (unsigned i = 0; i < keep.open_rects && inside; i++) {
      struct keep_rect both;

      inside = !keep_meets(&keep.open_rect[i], &box, &both);
   }
   if (inside)
      return true;
   if (!opaque || !whole || (draw->viewport != NULL && (draw->viewport[2] <= 0 || draw->viewport[3] <= 0)))
      return false;

   /* an opaque draw over open parts: it must be made of rectangles whose pixels are certain */
   const unsigned each = draw->primitive == 3 ? 6 : draw->primitive == 4 && n == 4 ? 4 : 0;

   if (each == 0 || n % each != 0 || n / each > 64)
      return false;
   for (unsigned q = 0; q < n / each; q++) {
      float c[6][3], a[2] = { 1e30f, 1e30f }, b[2] = { -1e30f, -1e30f };

      for (unsigned i = 0; i < each; i++) {
         if (!keep_vertex(run, draw, shape, q * each + i, c[i]))
            return false;
         /* (not clipped by its depth, whatever the last bit) */
         if (c[i][2] != 0.0f && c[i][2] != 1.0f && !(c[i][2] > 1e-4f && c[i][2] < 1.0f - 1e-4f))
            return false;
         for (unsigned k = 0; k < 2; k++) {
            a[k] = MIN2(a[k], c[i][k]);
            b[k] = MAX2(b[k], c[i][k]);
         }
      }

      if (b[0] - a[0] < 0.01f || b[1] - a[1] < 0.01f)
         return false;              /* (too thin to say) */

      unsigned corner[6];

      for (unsigned i = 0; i < each; i++) {
         corner[i] = 0;
         for (unsigned k = 0; k < 2; k++) {
            if (fabsf(c[i][k] - b[k]) < 0.002f)
               corner[i] |= 1u << k;
            else if (fabsf(c[i][k] - a[k]) >= 0.002f)
               return false;
         }
      }
      /* two halves of it: each triangle has three of its corners, and the ones they leave out are opposite */
      const unsigned *t0 = corner, *t1 = corner + (each == 6 ? 3 : 1);
      const unsigned has0 = 1u << t0[0] | 1u << t0[1] | 1u << t0[2], has1 = 1u << t1[0] | 1u << t1[1] | 1u << t1[2];

      if (util_bitcount(has0) != 3 || util_bitcount(has1) != 3 ||
          ((unsigned)ffs((int)(~has0 & 0xf)) - 1) != (((unsigned)ffs((int)(~has1 & 0xf)) - 1) ^ 3))
         return false;

      const struct keep_rect in = { (int)ceilf(MAX2(a[0], -1.0f) - 0.5f + e), (int)ceilf(MAX2(a[1], -1.0f) - 0.5f + e),
                                    (int)ceilf(MIN2(b[0], w + 1.0f) - 0.5f - e), (int)ceilf(MIN2(b[1], h + 1.0f) - 0.5f - e) };
      const struct keep_rect out = { (int)ceilf(MAX2(a[0], -1.0f) - 0.5f - e), (int)ceilf(MAX2(a[1], -1.0f) - 0.5f - e),
                                     (int)ceilf(MIN2(b[0], w + 1.0f) - 0.5f + e), (int)ceilf(MIN2(b[1], h + 1.0f) - 0.5f + e) };
      struct keep_rect r;

      if (memcmp(&in, &out, sizeof(in)) != 0)
         return false;              /* an edge through the middle of a pixel */
      if (keep_meets(&clip, &in, &r) && !keep_cover(run, &r))
         return false;
   }
   return true;
}

/* screens covered by the run's first `draws` draws */
static float
keep_area(const struct keep_run *run, unsigned draws)
{
   uint64_t sum = 0;

   for (unsigned i = 0; draws > 0 && i < run->covered[draws - 1]; i++)
      sum += (uint64_t)(run->rect[i].x1 - run->rect[i].x0) * (uint64_t)(run->rect[i].y1 - run->rect[i].y0);
   return (float)sum / ((float)run->w * (float)run->h);
}

/* ---- comparing ---- */

static bool
keep_agree(const struct keep_run *a, const struct keep_run *b, unsigned i)
{
   if (i >= a->draws || i >= b->draws || a->w != b->w || a->h != b->h || a->format != b->format || a->colors != b->colors)
      return false;

   const uint32_t from_a = i ? a->end[i - 1] : 0, from_b = i ? b->end[i - 1] : 0, len = a->end[i] - from_a;

   return b->end[i] - from_b == len && memcmp(a->bytes + from_a, b->bytes + from_b, len) == 0;
}

/* the first thing in which draw i of one is unlike the other's, in words */
static const char *
keep_unlike(const struct keep_run *a, const struct keep_run *b, unsigned i, char *text, size_t size)
{
   static const char *const parts[] = { "?", "its pipeline or its counts", "a texture", "a sampler", "constants", "vertices", "indices" };
   uint32_t pa = i ? a->end[i - 1] : 0, pb = i ? b->end[i - 1] : 0;

   while (pa < a->end[i] && pb < b->end[i]) {
      const struct keep_chunk *ca = (const struct keep_chunk *)(a->bytes + pa), *cb = (const struct keep_chunk *)(b->bytes + pb);
      const uint32_t whole = (uint32_t)(sizeof(*ca) + ALIGN_POT(ca->len, 8));
      const uint32_t *wa = (const uint32_t *)(ca + 1), *wb = (const uint32_t *)(cb + 1);

      if (memcmp(ca, cb, sizeof(*ca)) != 0) {
         snprintf(text, size, "%s, how much of it (%u, %u bytes)", parts[MIN2(ca->part, ARRAY_SIZE(parts) - 1)], ca->len, cb->len);
         return text;
      }
      for (uint32_t k = 0; k < ALIGN_POT(ca->len, 8) / 4; k++) {
         if (wa[k] == wb[k])
            continue;
         if (ca->part == KEEP_TEXTURE)
            snprintf(text, size, "%s %u", k < 2 ? "another texture at" : "the contents of texture", ca->slot);
         else
            snprintf(text, size, "%s%s %u, word %u of %u: %08x, %08x (%g, %g)", ca->stage == PIPE_SHADER_FRAGMENT ? "fragment " : "",
                     parts[MIN2(ca->part, ARRAY_SIZE(parts) - 1)], ca->slot, k, DIV_ROUND_UP(ca->len, 4), wa[k], wb[k], uif(wa[k]), uif(wb[k]));
         return text;
      }
      pa += whole;
      pb += whole;
   }
   return "its length";
}

/* ---- drawing a kept picture back ---- */

static bool
keep_quad(struct rwa_device *device)
{
   struct pipe_context *pipe = device->pipe;
   char why[200] = "";

   if (keep.vs != NULL)
      return true;
   if (keep.no_quad)
      return false;
   keep.no_quad = true;

   nir_shader *vs = quad_vertex_shader(device->nir_options, 0);
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, device->nir_options, "sweet keep");
   nir_variable *out = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "color");
   nir_variable *pos = nir_variable_create(b.shader, nir_var_system_value, glsl_vec4_type(), "position");
   nir_tex_instr *tex = nir_tex_instr_create(b.shader, 2);

   out->data.location = FRAG_RESULT_DATA0;
   pos->data.location = SYSTEM_VALUE_FRAG_COORD;
   b.shader->info.fs.origin_upper_left = true;   /* (as air_to_nir.c says of every shader) */
   tex->op = nir_texop_txf;
   tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
   tex->dest_type = nir_type_float32;
   tex->coord_components = 2;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_f2i32(&b, nir_trim_vector(&b, nir_load_var(&b, pos), 2)));
   tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_lod, nir_imm_int(&b, 0));
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(&b, &tex->instr);
   nir_store_var(&b, out, &tex->def, 0xf);
   b.shader->info.num_textures = 1;
   BITSET_SET(b.shader->info.textures_used, 0);
   BITSET_SET(b.shader->info.textures_used_by_txf, 0);
   b.shader->num_outputs = 1;

   keep.fs = make_stage_cso(device, b.shader, NULL, why, sizeof(why));

   void *made = vs != NULL ? make_stage_cso(device, vs, NULL, why, sizeof(why)) : NULL;

   ralloc_free(b.shader);
   ralloc_free(vs);

   struct pipe_blend_state blend = { .independent_blend_enable = 1, .max_rt = PIPE_MAX_COLOR_BUFS - 1 };

   blend.rt[0].colormask = PIPE_MASK_RGBA;
   keep.blend = pipe->create_blend_state(pipe, &blend);
   keep.dsa = pipe->create_depth_stencil_alpha_state(pipe, &(struct pipe_depth_stencil_alpha_state){ 0 });

   struct pipe_rasterizer_state rast = { .cull_face = PIPE_FACE_NONE, .half_pixel_center = 1, .bottom_edge_rule = 1,
                                         .depth_clip_near = 1, .depth_clip_far = 1, .line_width = 1.0f };

   keep.rast = pipe->create_rasterizer_state(pipe, &rast);
   rast.scissor = 1;
   keep.rast_scissor = pipe->create_rasterizer_state(pipe, &rast);

   struct pipe_vertex_element element = { .src_format = PIPE_FORMAT_R32G32B32A32_FLOAT, .src_stride = 16 };

   keep.velem = pipe->create_vertex_elements_state(pipe, 1, &element);
   keep.vbuf = pipe_buffer_create(device->screen, PIPE_BIND_VERTEX_BUFFER, PIPE_USAGE_DEFAULT, sizeof(rwa_quad_verts));
   if (made == NULL || keep.fs == NULL || keep.blend == NULL || keep.dsa == NULL || keep.rast == NULL ||
       keep.rast_scissor == NULL || keep.velem == NULL || keep.vbuf == NULL) {
      keep_say("air65: the pipeline that draws a kept picture back was not made (%s): off", why);
      keep.on = -1;
      return false;
   }
   pipe_buffer_write(pipe, keep.vbuf, 0, sizeof(rwa_quad_verts), rwa_quad_verts);
   keep.vs = made;
   keep.no_quad = false;
   return true;
}

/* a pass into `first`'s attachments begun with the picture's first `draws` draws, as its texture `from` shows them */
static bool
keep_paint(struct rwa_device *device, const struct rwa_draw *first, const struct keep_run *run, unsigned draws,
           struct rwa_texture *from)
{
   struct pipe_context *pipe = device->pipe;
   struct pipe_framebuffer_state fb = { .nr_cbufs = first->color_count, .samples = 1 };
   const unsigned rects = run->covered[draws - 1];
   const bool all = keep_area(run, draws) >= 1.0f;

   if (rects == 0 || !keep_quad(device))
      return false;
   sweet_air44_draw(pipe, first);
   for (unsigned i = 0; i < first->color_count; i++) {
      struct rwa_texture *t = (struct rwa_texture *)first->color[i];

      if (t->rt == NULL)
         t->rt = pipe->create_surface(pipe, t->res, &(struct pipe_surface){ .format = t->res->format });
      if (t->rt == NULL)
         return false;
      fb.cbufs[i] = t->rt;
   }
   if (from->view == NULL) {
      struct pipe_sampler_view tmpl = { 0 };

      u_sampler_view_default_template(&tmpl, from->res, from->res->format);
      from->view = pipe->create_sampler_view(pipe, from->res, &tmpl);
      if (from->view == NULL)
         return false;
   }
   fb.width = first->color[0]->shape.width;
   fb.height = first->color[0]->shape.height;
   /* the passes before it sent off, as rwa_render_draw does when the attachments change */
   if (sweet_pass_cbuf != fb.cbufs[0] || sweet_pass_zs != NULL) {
      if (sweet_pass_cbuf != NULL || sweet_pass_zs != NULL)
         pipe->flush(pipe, NULL, 0);
      sweet_pass_cbuf = fb.cbufs[0];
      sweet_pass_zs = NULL;
   }
   pipe->set_framebuffer_state(pipe, &fb);

   const float w = (float)fb.width, h = (float)fb.height;
   void *sampler = keep.sampler != NULL ? keep.sampler : default_sampler(device);
   struct pipe_vertex_buffer vb = { 0 };

   pipe->set_viewport_states(pipe, 0, 1, &(struct pipe_viewport_state){
      .scale = { w / 2.0f, -(h / 2.0f), 1.0f }, .translate = { w / 2.0f, h / 2.0f, 0.0f } });
   pipe->bind_blend_state(pipe, keep.blend);
   pipe->bind_depth_stencil_alpha_state(pipe, keep.dsa);
   pipe->set_stencil_ref(pipe, (struct pipe_stencil_ref){ { 0 } });
   pipe->bind_rasterizer_state(pipe, all ? keep.rast : keep.rast_scissor);
   pipe->bind_vs_state(pipe, keep.vs);
   pipe->bind_fs_state(pipe, keep.fs);
   pipe->bind_vertex_elements_state(pipe, keep.velem);
   pipe_resource_reference(&vb.buffer.resource, keep.vbuf);
   pipe->set_vertex_buffers(pipe, 1, &vb);
   pipe->set_sampler_views(pipe, PIPE_SHADER_FRAGMENT, 0, 1, 0, false, &from->view);
   if (sampler != NULL)
      pipe->bind_sampler_states(pipe, PIPE_SHADER_FRAGMENT, 0, 1, &sampler);

   /* the pass's own clears; and what is about to be covered whole is not loaded first */
   for (unsigned i = 0; i < first->color_count && i < 8; i++) {
      union pipe_color_union one = { 0 };

      if (i == 0 && !all)
         continue;
      if (i > 0 && !keep_clears(first, i))
         continue;
      if (i > 0)
         memcpy(one.f, first->sweet_clear_mask != 0 ? first->sweet_clear[i] : first->clear_color, sizeof(one.f));
      pipe->clear(pipe, PIPE_CLEAR_COLOR0 << i, NULL, &one, 0.0, 0);
   }

   struct pipe_draw_info info = { .mode = MESA_PRIM_TRIANGLE_STRIP, .index_bounds_valid = true, .max_index = 3, .instance_count = 1 };
   struct pipe_draw_start_count_bias quad = { .count = 4 };

   sweet_air19_current_label = "kept";
   for (unsigned i = 0; i < (all ? 1 : rects); i++) {
      if (!all)
         pipe->set_scissor_states(pipe, 0, 1, &(struct pipe_scissor_state){
            .minx = run->rect[i].x0, .miny = run->rect[i].y0, .maxx = run->rect[i].x1, .maxy = run->rect[i].y1 });
      pipe->draw_vbo(pipe, &info, 0, NULL, &quad, 1);
   }
   sweet_air19_current_label = NULL;

   struct pipe_sampler_view *no_view = NULL;

   pipe->set_sampler_views(pipe, PIPE_SHADER_FRAGMENT, 0, 1, 0, false, &no_view);
   pipe->set_framebuffer_state(pipe, &(struct pipe_framebuffer_state){ 0 });
   for (unsigned i = 0; i < first->color_count; i++)
      first->color[i]->sweet_written = sweet_keep_next();
   return true;
}

/* ---- holding draws ---- */

static bool
keep_take(struct keep_held *h, struct rwa_render *render, const struct rwa_draw *draw)
{
   if (draw->color_count > 8 || draw->vertex.buffer_count > KEEP_SLOTS ||
       draw->vertex.texture_count > KEEP_SLOTS || draw->vertex.sampler_count > KEEP_SLOTS ||
       draw->fragment.buffer_count > KEEP_SLOTS || draw->fragment.texture_count > KEEP_SLOTS ||
       draw->fragment.sampler_count > KEEP_SLOTS || draw->vertex_stream_count > KEEP_SLOTS ||
       draw->vertex_buffer_table_count > KEEP_SLOTS || draw->fragment_buffer_table_count > KEEP_SLOTS)
      return false;

#define KEEP_TAKE(field, room, count) \
   do { \
      if ((field) != NULL) { \
         memcpy((room), (field), (count) * sizeof((room)[0])); \
         (field) = (room); \
      } \
   } while (0)
   h->render = render;
   h->draw = *draw;
   KEEP_TAKE(h->draw.color, h->color, draw->color_count);
   KEEP_TAKE(h->draw.color_level, h->color_level, draw->color_count);
   KEEP_TAKE(h->draw.clear_color, h->clear_color, 4);
   KEEP_TAKE(h->draw.viewport, h->viewport, 4);
   KEEP_TAKE(h->draw.depth_range, h->depth_range, 2);
   KEEP_TAKE(h->draw.scissor, h->scissor, 4);
   KEEP_TAKE(h->draw.vertex.buffers, h->vertex_buffers, draw->vertex.buffer_count);
   KEEP_TAKE(h->draw.vertex.textures, h->vertex_textures, draw->vertex.texture_count);
   KEEP_TAKE(h->draw.vertex.samplers, h->vertex_samplers, draw->vertex.sampler_count);
   KEEP_TAKE(h->draw.fragment.buffers, h->fragment_buffers, draw->fragment.buffer_count);
   KEEP_TAKE(h->draw.fragment.textures, h->fragment_textures, draw->fragment.texture_count);
   KEEP_TAKE(h->draw.fragment.samplers, h->fragment_samplers, draw->fragment.sampler_count);
   KEEP_TAKE(h->draw.vertex_streams, h->streams, draw->vertex_stream_count);
   KEEP_TAKE(h->draw.vertex_buffer_table, h->vertex_table, draw->vertex_buffer_table_count);
   KEEP_TAKE(h->draw.fragment_buffer_table, h->fragment_table, draw->fragment_buffer_table_count);
#undef KEEP_TAKE
   return true;
}

static bool
keep_hold(struct rwa_render *render, const struct rwa_draw *draw)
{
   if (keep.holding >= KEEP_DRAWS || !keep_take(&keep.held[keep.holding], render, draw))
      return false;
   keep.holding++;
   return true;
}

/* a draw of the pass drawn; its first, when all of the target is known to be covered, without loading the old picture (air66) */
static int
keep_draw(struct rwa_render *render, const struct rwa_draw *draw, bool first, char *why, size_t why_size)
{
   if (!first || keep.now.draws == 0 || keep.open_rects != 0 || keep_clears(draw, 0))
      return rwa_render_draw_now(render, draw, why, why_size);

   struct rwa_draw cleared = *draw;

   cleared.sweet_clear_mask |= 1;
   memset(cleared.sweet_clear[0], 0, sizeof(cleared.sweet_clear[0]));
   keep.n_noload++;
   return rwa_render_draw_now(render, &cleared, why, why_size);
}

/*
 * Held draws [from, to) drawn: where they were meant to go, or into `target` in place of the pass's first attachment. That
 * begins as `ground` everywhere (what the draws do not cover is not looked at, and what they do must not depend on it).
 */
static bool
keep_draw_held(unsigned from, unsigned to, struct rwa_texture *target, const float ground[4])
{
   bool fine = true;

   for (unsigned i = from; i < to; i++) {
      struct keep_held *h = &keep.held[i];
      struct rwa_texture *own = h->color[0];
      char why[256] = "";
      int rc;

      if (target == NULL) {
         rc = keep_draw(h->render, &h->draw, i == 0, why, sizeof(why));
      } else {
         struct rwa_draw d = h->draw;

         h->color[0] = target;
         if (i == 0 && !keep_clears(&d, 0)) {
            d.sweet_clear_mask |= 1;
            memcpy(d.sweet_clear[0], ground, sizeof(d.sweet_clear[0]));
         }
         rc = rwa_render_draw_now(h->render, &d, why, sizeof(why));
         h->color[0] = own;
      }
      if (rc != 0) {
         static unsigned said;

         fine = false;
         if (said++ < 8)
            keep_say("air65: a draw that was held was refused later: %s", why);
      }
   }
   return fine;
}

/* ---- air75: fills that hide everything ---- */

/* all of the target open (nothing covered it yet), or known from the start */
static void
keep_all_open(bool open)
{
   const struct keep_rect target = { 0, 0, (int)keep.now.w, (int)keep.now.h };

   keep.now.covered[0] = open ? 0 : 1;
   keep.open_rects = open ? 1 : 0;
   *(open ? &keep.open_rect[0] : &keep.now.rect[0]) = target;
}

/* whether the draw, before any other of its pass, gives every pixel of the target one opaque colour */
static bool
keep_hides_all(const struct rwa_render *render, const struct rwa_draw *draw, float colour[4])
{
   struct keep_shape shape;
   float size = 0;

   if (!keep.wipes || !keep_is_fill(render->sweet_label) || draw->vertex_count == 0)
      return false;
   if (!(render->sweet_loads[0].shows & render->sweet_loads[1].hands_on)) {
      static unsigned said;

      if (said++ < 4)
         keep_say("air75: %s is not looked at: its fragment stage shows input %#x, its vertex stage hands on the colour in %#x",
                  render->sweet_label, render->sweet_loads[0].shows, render->sweet_loads[1].hands_on);
      return false;
   }

   bool all = keep_note(&keep.now, render, draw, &shape) == NULL && shape.colour >= 0 && shape.vertices != NULL && keep_is_opaque(render, &shape);

   for (unsigned v = 1; all && v < shape.vertex_count; v++)
      all = memcmp(shape.vertices + shape.colour, shape.vertices + (size_t)v * shape.each + shape.colour, 8) == 0;
   if (all) {
      uint16_t half[4];

      memcpy(half, shape.vertices + shape.colour, sizeof(half));
      for (unsigned c = 0; c < 4; c++) {
         colour[c] = _mesa_half_to_float(half[c]);
         all = all && colour[c] >= 0.0f && colour[c] <= 1.0f;   /* (no NaN either) */
      }

      const unsigned open = keep.open_rects;

      keep_all_open(true);
      all = all && keep_follow(&keep.now, render, draw, &shape, &size) && keep.open_rects == 0;
      keep_all_open(open != 0);
   }
   keep.now.at = 0;
   return all;
}

/* taken: the pass's clear now, unless nothing follows it */
static bool
keep_wipe(struct rwa_render *render, const struct rwa_draw *draw, const float colour[4])
{
   if (!keep.wiped) {
      keep.wipe_mask = 0;
      memset(keep.wipe_clear, 0, sizeof(keep.wipe_clear));
      for (unsigned i = 1; i < draw->color_count && i < 8; i++) {
         if (!keep_clears(draw, i))
            continue;
         keep.wipe_mask |= 1u << i;
         memcpy(keep.wipe_clear[i], draw->sweet_clear_mask != 0 ? draw->sweet_clear[i] : draw->clear_color, sizeof(keep.wipe_clear[i]));
      }
   }
   if (!keep_take(&keep.wipe, render, draw))
      return false;
   keep.wipe_mask |= 1;
   memcpy(keep.wipe_clear[0], colour, sizeof(keep.wipe_clear[0]));
   keep.n_wiped++;
   keep.n_wiped_passes += !keep.wiped;
   keep.wiped = true;
   keep_all_open(false);
   return true;
}

/* the draw that begins the pass, with the fills before it as its clear */
static const struct rwa_draw *
keep_wiped(const struct rwa_draw *draw, struct rwa_draw *with)
{
   if (!keep.wiped)
      return draw;
   *with = *draw;
   with->clear_color = NULL;
   with->sweet_clear_mask = keep.wipe_mask;
   memcpy(with->sweet_clear, keep.wipe_clear, sizeof(with->sweet_clear));
   return with;
}

/* the pass ends and nothing followed: the fill itself */
static void
keep_unwipe(void)
{
   struct rwa_draw with;
   char why[256] = "";

   if (!keep.wiped)
      return;
   keep_wiped(&keep.wipe.draw, &with);
   keep.wiped = false;
   if (rwa_render_draw_now(keep.wipe.render, &with, why, sizeof(why)) != 0 && keep.failed++ < 8)
      keep_say("air75: a fill that was held was refused later: %s", why);
}

/* what is held begins the pass now: from the best picture, or drawn after all */
static void
keep_settle(void)
{
   if (!keep.open || keep.settled)
      return;
   keep.settled = true;
   if (keep.best >= 0 && keep.holding > 0) {
      struct keep_picture *k = &keep.kept[keep.best];

      if (keep_paint(keep.device, &keep.held[0].draw, &k->run, k->run.draws, k->texture)) {
         k->run.used = keep.passes;
         keep.n_painted++;
         keep.n_spared += k->run.draws;
         keep.layers_spared += k->run.layers[k->run.draws - 1];
         keep_draw_held(k->run.draws, keep.holding, NULL, NULL);
         keep.holding = 0;
         return;
      }
   }
   keep.best = -1;
   if (keep.holding > KEEP_COVER)
      keep.n_after_all++;
   keep_draw_held(0, keep.holding, NULL, NULL);
   keep.holding = 0;
}

/* ---- a picture made, and checked ---- */

static struct rwa_texture *
keep_texture(const struct rwa_texture *like)
{
   const struct rwa_texture_shape shape = {
      .pixel_format = like->shape.pixel_format, .type = RWA_TYPE_2D, .width = like->shape.width, .height = like->shape.height,
      .depth = 1, .array_length = 1, .mip_levels = 1, .sample_count = 1,
      .usage = RWA_USAGE_SHADER_READ | RWA_USAGE_RENDER_TARGET };
   char why[200] = "";
   struct rwa_texture *t = texture_of_shape(keep.device, &shape, NULL, why, sizeof(why));

   if (t == NULL)
      keep_say("air65: no texture for a kept picture: %s", why);
   return t;
}

/* the first `draws` held draws drawn into `into`, over the picture there is of the first of them, if any */
static bool
keep_draw_into(struct rwa_texture *into, unsigned draws, int over, const float ground[4])
{
   struct keep_held *first = &keep.held[0];
   unsigned from = 0;

   if (over >= 0) {
      const struct keep_picture *k = &keep.kept[over];
      struct rwa_texture *own = first->color[0];

      first->color[0] = into;
      const bool painted = keep_paint(keep.device, &first->draw, &k->run, k->run.draws, k->texture);
      first->color[0] = own;
      if (!painted)
         return false;
      from = k->run.draws;
   }
   return keep_draw_held(from, draws, into, ground);
}

/* the same draws drawn once more and strips of the two pictures read back: false if a pixel is not the same */
static bool
keep_right(struct keep_picture *k)
{
   const unsigned w = k->texture->shape.width, h = k->texture->shape.height, rows = MIN2(4u, h), strips = 6;
   const size_t stride = (size_t)w * 4;
   uint8_t *a = malloc(stride * rows * 2), *b = a != NULL ? a + stride * rows : NULL;
   struct rwa_texture *again = a != NULL ? keep_texture(k->texture) : NULL;
   unsigned wrong = 0, looked = 0, where[2] = { 0, 0 };
   uint32_t was[2] = { 0, 0 };
   const uint64_t t0 = os_time_get_nano();
   /* (over another ground than the picture's: a pixel that shows it was not covered after all) */
   bool read = again != NULL && keep_draw_into(again, k->run.draws, -1, (const float[4]){ 0.9f, 0.2f, 0.7f, 0.4f });
   char why[200] = "";

   for (unsigned s = 0; read && s < strips; s++) {
      const unsigned origin[3] = { 0, (unsigned)((uint64_t)(h - rows) * (2 * s + 1) / (2 * strips)), 0 }, size[3] = { w, rows, 1 };

      read = rwa_texture_read(k->texture, 0, 0, origin, size, a, stride, why, sizeof(why)) == 0 &&
             rwa_texture_read(again, 0, 0, origin, size, b, stride, why, sizeof(why)) == 0;
      for (unsigned i = 0; read && i < w * rows; i++) {
         const int x = (int)(i % w), y = (int)(origin[1] + i / w);
         bool shown = false;

         for (unsigned r = 0; r < k->run.covered[k->run.draws - 1] && !shown; r++) {
            const struct keep_rect *c = &k->run.rect[r];

            shown = x >= c->x0 && x < c->x1 && y >= c->y0 && y < c->y1;
         }
         if (!shown)
            continue;
         looked++;
         if (memcmp(a + 4 * i, b + 4 * i, 4) != 0 && wrong++ == 0) {
            where[0] = (unsigned)x;
            where[1] = (unsigned)y;
            memcpy(&was[0], a + 4 * i, 4);
            memcpy(&was[1], b + 4 * i, 4);
         }
      }
   }
   if (!read)
      keep_say("air65: check %u could not be made: %s", keep.checks_done, why);
   else if (wrong == 0)
      keep_say("air65: check %u: a kept picture of %u draws (%.1f screens) and those draws drawn again are the same in all %u pixels "
               "looked at (%.1f ms)", keep.checks_done, k->run.draws, k->run.layers[k->run.draws - 1], looked,
               (os_time_get_nano() - t0) / 1e6);
   else
      keep_say("air65: check %u: %u of %u pixels of a kept picture of %u draws are WRONG, the first at %u,%u: %08x, drawn again %08x; "
               "off from now on", keep.checks_done, wrong, looked, k->run.draws, where[0], where[1], was[0], was[1]);
   if (again != NULL)
      rwa_texture_destroy(again);
   free(a);
   return wrong == 0;
}

/* ---- a pass ---- */

static void
keep_line(void)
{
   const uint64_t t = os_time_get_nano();
   unsigned pictures = 0;

   if (keep.said_at == 0)
      keep.said_at = t;
   if (t - keep.said_at < 10 * KEEP_SEC)
      return;
   for (unsigned i = 0; i < KEEP_KEPT; i++)
      pictures += keep.kept[i].texture != NULL;
   if (keep.n_passes > 0)
      keep_say("air65 %us: %u passes of the whole screen looked at, %u begun with a kept picture (%.1f draws and %.1f screens of "
               "drawing spared each), %u held and drawn after all, %u let go early; %u pictures made, %u there; %u loads of the old "
               "picture left out; %u fills of the whole screen left to the clear of %u passes (air75); %.1f us a draw looked at",
               (unsigned)((t - keep.said_at) / KEEP_SEC), keep.n_passes, keep.n_painted,
               keep.n_painted ? (double)keep.n_spared / keep.n_painted : 0.0,
               keep.n_painted ? keep.layers_spared / keep.n_painted : 0.0, keep.n_after_all, keep.n_let_go, keep.n_made, pictures,
               keep.n_noload, keep.n_wiped, keep.n_wiped_passes, keep.n_draws ? keep.ns / 1e3 / keep.n_draws : 0.0);
   keep.said_at = t;
   keep.n_passes = keep.n_painted = keep.n_made = keep.n_after_all = keep.n_draws = keep.n_spared = keep.n_noload = keep.n_let_go = 0;
   keep.n_wiped = keep.n_wiped_passes = 0;
   keep.layers_spared = 0;
   keep.ns = 0;
   keep.ends_said = 0;
}

/* whether another line about where a comparison ends is due: three in ten seconds, sixty a boot */
static bool
keep_may_say(void)
{
   if (keep.ends_said >= 3 || keep.ends_said_all >= 60)
      return false;
   keep.ends_said++;
   keep.ends_said_all++;
   return true;
}

static void
keep_copy_run(struct keep_run *to, const struct keep_run *from, unsigned draws)
{
   to->w = from->w;
   to->h = from->h;
   to->format = from->format;
   to->colors = from->colors;
   to->draws = draws;
   to->more = from->more;
   to->at = from->end[draws - 1];
   to->used = keep.passes;
   memcpy(to->end, from->end, draws * sizeof(to->end[0]));
   memcpy(to->layers, from->layers, draws * sizeof(to->layers[0]));
   memcpy(to->covered, from->covered, draws * sizeof(to->covered[0]));
   memcpy(to->rect, from->rect, sizeof(to->rect));
   memcpy(to->bytes, from->bytes, to->at);
}

/* a picture wanted of the first `draws` draws of this pass, in place of the one longest unused */
static void
keep_want(unsigned draws)
{
   int to = -1;

   for (unsigned i = 0; i < KEEP_KEPT; i++) {
      const struct keep_picture *k = &keep.kept[i];

      if ((int)i == keep.best)
         continue;
      if (k->run.draws == 0 || k->texture == NULL) {   /* (free, or wanted and never drawn) */
         to = (int)i;
         break;
      }
      if (to < 0 || k->run.used < keep.kept[to].run.used)
         to = (int)i;
   }

   struct keep_picture *k = &keep.kept[to];

   if (k->texture != NULL)
      rwa_texture_destroy(k->texture);
   k->texture = NULL;
   k->checked = false;
   keep_copy_run(&k->run, &keep.now, draws);
}

/* what the pass that ends began with is remembered, and whether a picture of it is wanted decided */
static void
keep_learn(void)
{
   struct keep_run *now = &keep.now;
   const int best = keep.best;

   if (now->draws == 0)
      return;

   const unsigned same = keep.same;
   int to = keep.like;
   struct keep_run *old = to >= 0 ? &keep.seen[to] : NULL;
   const bool all = old != NULL && same >= old->draws && old->more;   /* it may go on being the same: it was not noted further */

   if (same > 1 && same < now->draws && same < old->draws && keep_may_say()) {
      char text[200];

      keep_say("air65: as before up to draw %u (%.1f screens) of a pass of %ux%u; the next differs in %s", same, now->layers[same - 1],
               now->w, now->h, keep_unlike(now, old, same, text, sizeof(text)));
   }
   /* it takes the place of the one it began like, if that is most of either; else of the one longest gone (a frame has several
    * passes that begin with the same fill) */
   if (old == NULL || 2 * same < MIN2(now->draws, old->draws)) {
      to = 0;
      for (unsigned s = 1; s < KEEP_SEEN; s++) {
         if (keep.seen[s].used < keep.seen[to].used)
            to = (int)s;
      }
   }
   keep_copy_run(&keep.seen[to], now, now->draws);

   if (same < 2 || all || keep.passes - keep.made_at < KEEP_WAIT)
      return;

   /* is it worth a picture? It costs its own area to draw back, the picture there is already does too */
   const float spares = now->layers[same - 1] - (best >= 0 ? now->layers[keep.kept[best].run.draws - 1] : keep_area(now, same));
   const unsigned shown = best >= 0 ? keep.kept[best].run.draws : 0;

   if (now->covered[same - 1] == 0 || (spares < KEEP_WORTH && !(best >= 0 && same - shown >= 12)))
      return;
   for (unsigned i = 0; i < KEEP_KEPT; i++) {
      unsigned n = 0;

      if (keep.kept[i].run.draws != same)
         continue;
      while (n < same && keep_agree(now, &keep.kept[i].run, n))
         n++;
      if (n == same)
         return;                    /* there, or wanted already */
   }
   keep_want(same);
}

static void
keep_drop_pictures(void)
{
   for (unsigned i = 0; i < KEEP_KEPT; i++) {
      if (keep.kept[i].texture != NULL)
         rwa_texture_destroy(keep.kept[i].texture);
      keep.kept[i].texture = NULL;
      keep.kept[i].run.draws = 0;
   }
}

static void
sweet_keep_ends(void)
{
   if (keep.busy || !keep.open)
      return;
   keep.busy = true;
   keep_unwipe();
   keep_settle();
   if (keep.on > 0)
      keep_learn();
   else
      keep_drop_pictures();         /* off since a moment ago */
   keep.open = keep.looking = false;
   keep.now.draws = 0;
   keep.busy = false;
}

static bool
keep_same_pass(const struct rwa_draw *draw)
{
   if (!keep.open || draw->color_count != keep.colors || draw->depth != keep.depth || draw->clear_color != NULL ||
       draw->sweet_clear_mask != 0 || draw->clear_depth != NULL || draw->clear_stencil != NULL)
      return false;
   for (unsigned i = 0; i < keep.colors; i++) {
      if (draw->color[i] != keep.color[i] || (draw->color_level != NULL && draw->color_level[i] != 0))
         return false;
   }
   return true;
}

/* a pass begins: whether it is one to look at, by its attachments */
static void
keep_begins(const struct rwa_draw *draw)
{
   const struct rwa_texture *t = draw->color[0];

   keep.open = keep.settled = true;
   keep.looking = keep.wiped = false;
   keep.holding = keep.draws = keep.same = 0;
   keep.best = keep.like = -1;
   keep.colors = draw->color_count;
   keep.depth = draw->depth;
   keep.now.draws = keep.now.at = 0;
   keep.now.more = false;
   if (draw->color_count > 8) {
      keep.open = false;
      return;
   }
   for (unsigned i = 0; i < draw->color_count; i++)
      keep.color[i] = draw->color[i];
   if (t == NULL || draw->depth != NULL || t->shape.type != RWA_TYPE_2D ||
       (uint64_t)t->shape.width * t->shape.height < KEEP_SCREEN || t->shape.width > 8192 || t->shape.height > 8192 ||
       t->res->nr_samples > 1 || (t->res->format != PIPE_FORMAT_B8G8R8A8_UNORM && t->res->format != PIPE_FORMAT_R8G8B8A8_UNORM))
      return;
   for (unsigned i = 0; i < draw->color_count; i++) {
      const struct rwa_texture *o = draw->color[i];

      if (o == NULL || (draw->color_level != NULL && draw->color_level[i] != 0) || o->shape.width != t->shape.width ||
          o->shape.height != t->shape.height || o->res->nr_samples > 1)
         return;
      if (i > 0 && !keep_clears(draw, i))
         return;                    /* what is in it would matter */
   }
   keep.now.w = t->shape.width;
   keep.now.h = t->shape.height;
   keep.now.format = t->res->format;
   keep.now.colors = draw->color_count;
   keep.looking = true;
   keep_all_open(!keep_clears(draw, 0));
}

/* why a pass is not looked at, once for each name of its first draw (twelve of them) */
static void
keep_say_not(const struct rwa_render *render, const struct rwa_draw *draw, const struct keep_shape *shape, const char *no)
{
   static char said[12][40];
   static unsigned kinds;
   float a[3] = { 0 }, b[3] = { 0 };
   uint16_t alpha = 0;

   for (unsigned k = 0; k < kinds; k++) {
      if (strncmp(said[k], render->sweet_label, sizeof(said[k]) - 1) == 0)
         return;
   }
   if (kinds >= ARRAY_SIZE(said))
      return;
   snprintf(said[kinds++], sizeof(said[0]), "%.39s", render->sweet_label);
   if (shape->has_matrix && shape->vertices != NULL && shape->position >= 0) {
      keep_vertex(&keep.now, draw, shape, 0, a);
      keep_vertex(&keep.now, draw, shape, draw->vertex_count - 1, b);
      if (shape->colour >= 0)
         memcpy(&alpha, shape->vertices + shape->colour + 6, 2);
   }
   keep_say("air65: a pass of %ux%u begins with %s (%s), primitive %u, %u vertices from %.1f,%.1f,%g to %.1f,%.1f,%g, alpha %04x, "
            "clipped to %d,%d %dx%d: not looked at, %s", keep.now.w, keep.now.h, render->sweet_label[0] ? render->sweet_label : "no name",
            render->vinfo.entry_point ? render->vinfo.entry_point : "?", draw->primitive, draw->vertex_count, a[0], a[1], a[2], b[0],
            b[1], b[2], alpha, draw->scissor ? (int)draw->scissor[0] : 0, draw->scissor ? (int)draw->scissor[1] : 0,
            draw->scissor ? (int)draw->scissor[2] : -1, draw->scissor ? (int)draw->scissor[3] : -1, no);
}

/* draw number keep.draws of a pass that is looked at */
static int
keep_next_draw(struct rwa_render *render, const struct rwa_draw *draw, char *why, size_t why_size)
{
   struct keep_run *now = &keep.now;
   struct rwa_draw with;
   float colour[4];

   if (keep.draws == 0) {
      if (keep_hides_all(render, draw, colour) && keep_wipe(render, draw, colour))
         return 0;
      draw = keep_wiped(draw, &with);
      keep.wiped = false;
   }

   const unsigned i = keep.draws++;
   struct keep_shape shape;
   const char *no = i >= KEEP_DRAWS ? keep_too_much : keep_note(now, render, draw, &shape);
   float size = 0;

   if (no == NULL && !keep_follow(now, render, draw, &shape, &size)) {
      now->at = i ? now->end[i - 1] : 0;
      no = "it needs what was in the target";
   }
   if (i == 0 && no != NULL) {
      /* a pass that goes on from what is there, or that cannot be compared: nothing for us */
      keep_say_not(render, draw, &shape, no);
      keep.looking = false;
      return rwa_render_draw_now(render, draw, why, why_size);
   }
   if (i == 0) {
      keep.n_passes++;
      keep.passes++;
      keep.settled = false;
      keep.enough = KEEP_FIRST;
      keep.seen_agree = (1u << KEEP_SEEN) - 1;
      keep.kept_agree = 0;
      for (unsigned k = 0; k < KEEP_KEPT; k++) {
         if (keep.kept[k].run.draws > 0)
            keep.kept_agree |= 1u << k;
      }
   }
   keep.n_draws++;
   if (no != NULL) {
      keep_settle();
      keep.looking = false;
      if (i > 1 && keep.same >= i && keep_may_say())
         keep_say("air65: draw %u of a pass of %ux%u (%.1f screens before it), %s, ends the comparison: %s", i, now->w, now->h,
                  now->layers[i - 1], render->sweet_label[0] ? render->sweet_label : "no name", no);
      return keep_draw(render, draw, i == 0, why, why_size);
   }
   now->end[i] = now->at;
   now->layers[i] = size + (i ? now->layers[i - 1] : 0);
   now->draws = i + 1;

   /* which passes before began with these draws too; one that did says how many more are worth noting */
   for (unsigned s = 0; s < KEEP_SEEN; s++) {
      if ((keep.seen_agree & (1u << s)) && !keep_agree(now, &keep.seen[s], i))
         keep.seen_agree &= ~(1u << s);
   }
   if (keep.seen_agree != 0) {
      keep.like = ffs((int)keep.seen_agree) - 1;
      keep.same = i + 1;
      keep.enough = MIN2(KEEP_DRAWS, 2 * (i + 1) + KEEP_FIRST);
   }

   /* which pictures show them, and whether one may show still more of what comes */
   bool hope = i + 1 < KEEP_COVER && keep.open_rects != 0;
   int complete = -1;

   for (unsigned k = 0; k < KEEP_KEPT && !keep.settled; k++) {
      if (!(keep.kept_agree & (1u << k)))
         continue;
      if (!keep_agree(now, &keep.kept[k].run, i))
         keep.kept_agree &= ~(1u << k);
      else if (keep.kept[k].run.draws > i + 1)
         hope = true;
      else if (complete < 0 || keep.kept[complete].texture == NULL)
         complete = (int)k;
   }

   int rc = 0;

   if (keep.settled) {
      rc = keep_draw(render, draw, i == 0, why, why_size);
   } else if ((!hope && complete < 0) || !keep_hold(render, draw)) {
      keep_settle();
      rc = keep_draw(render, draw, i == 0, why, why_size);
   } else if (complete >= 0) {
      struct keep_picture *k = &keep.kept[complete];
      const uint64_t t = os_time_get_nano();

      if (k->texture == NULL) {
         /* wanted by the pass before: this one draws them into a picture of their own */
         k->texture = keep_texture(keep.held[0].color[0]);
         if (k->texture != NULL && !keep_draw_into(k->texture, i + 1, keep.best, (const float[4]){ 0 })) {
            rwa_texture_destroy(k->texture);
            k->texture = NULL;
         }
         keep.made_at = keep.passes;
         if (k->texture != NULL) {
            keep.n_made++;
            k->run.used = keep.passes;
         } else {
            k->run.draws = 0;
            if (++keep.failed >= 8)
               keep.on = -1;        /* (said by then) */
         }
      } else if (!k->checked && keep.checks && keep.checks_done < KEEP_CHECKS &&
                 (keep.checked_at == 0 || t - keep.checked_at > 30 * KEEP_SEC)) {
         keep.checked_at = t;
         keep.checks_done++;
         k->checked = true;
         if (!keep_right(k)) {
            keep.best = -1;
            keep_settle();
            keep.looking = false;
            keep.on = -1;
            return 0;
         }
      }
      if (k->texture != NULL)
         keep.best = complete;
      if (!hope)
         keep_settle();
   }
   if (keep.draws >= keep.enough && keep.settled) {
      now->more = true;
      keep.looking = false;         /* what comes is not noted */
   }
   return rc;
}

static int
sweet_keep_draw(struct rwa_render *render, const struct rwa_draw *draw, char *why, size_t why_size)
{
   if (draw == NULL || keep.busy || !keep_is_on(render->device) || draw->color_count == 0 || draw->color == NULL) {
      if (!keep.busy)
         sweet_keep_ends();
      return rwa_render_draw_now(render, draw, why, why_size);
   }
   if (!keep_same_pass(draw)) {
      sweet_keep_ends();
      keep_begins(draw);
      if (keep.looking)
         keep_line();
   }
   if (!keep.looking)
      return rwa_render_draw_now(render, draw, why, why_size);

   const uint64_t t0 = os_time_get_nano();

   keep.busy = true;

   const int rc = keep_next_draw(render, draw, why, why_size);

   keep.busy = false;
   keep.ns += os_time_get_nano() - t0;
   return rc;
}

static bool
keep_uses(const struct keep_held *h, const void *thing)
{
   const struct rwa_draw *d = &h->draw;
   bool uses = h->render == thing || d->index_buffer == thing;

   for (unsigned k = 0; k < d->color_count; k++)
      uses |= d->color[k] == thing;
   for (unsigned s = 0; s < 2; s++) {
      const struct rwa_bindings *b = s == 0 ? &d->fragment : &d->vertex;

      for (unsigned k = 0; k < b->buffer_count; k++)
         uses |= b->buffers[k] == thing;
      for (unsigned k = 0; k < b->texture_count; k++)
         uses |= b->textures[k] == thing;
      for (unsigned k = 0; k < b->sampler_count; k++)
         uses |= b->samplers[k] == thing;
   }
   for (unsigned k = 0; k < d->vertex_stream_count && d->vertex_streams != NULL; k++)
      uses |= d->vertex_streams[k].buffer == thing;
   return uses;
}

static void
sweet_keep_touches(const void *thing)
{
   sweet_sharp_touches(thing);      /* air67 */
   if (keep.busy || !keep.open || thing == NULL)
      return;
   /* an attachment of the pass (written or gone behind its back): the pass is over, whatever it holds */
   for (unsigned i = 0; i < keep.colors; i++) {
      if (keep.color[i] == thing) {
         sweet_keep_ends();
         return;
      }
   }
   if (keep.depth == thing || (keep.wiped && keep_uses(&keep.wipe, thing))) {
      sweet_keep_ends();
      return;
   }
   for (unsigned i = 0; i < keep.holding; i++) {
      if (keep_uses(&keep.held[i], thing)) {
         keep.n_let_go++;
         keep.busy = true;
         keep_settle();
         keep.busy = false;
         return;
      }
   }
}

/* the device closes: its textures and states go with it */
static void
sweet_keep_forgets(const struct rwa_device *device)
{
   sweet_sharp_forgets(device);
   if (keep.device != device || keep.on == 0)
      return;
   sweet_keep_ends();
   keep.busy = true;

   struct pipe_context *pipe = keep.device->pipe;

   keep_drop_pictures();
   for (unsigned i = 0; i < KEEP_SEEN; i++)
      keep.seen[i].draws = 0;
   if (keep.vs != NULL) {
      pipe->bind_vs_state(pipe, NULL);
      pipe->bind_fs_state(pipe, NULL);
      pipe->bind_blend_state(pipe, NULL);
      pipe->bind_depth_stencil_alpha_state(pipe, NULL);
      pipe->bind_rasterizer_state(pipe, NULL);
      pipe->bind_vertex_elements_state(pipe, NULL);
      pipe->set_vertex_buffers(pipe, 0, NULL);
      pipe->delete_vs_state(pipe, keep.vs);
      pipe->delete_fs_state(pipe, keep.fs);
      pipe->delete_blend_state(pipe, keep.blend);
      pipe->delete_depth_stencil_alpha_state(pipe, keep.dsa);
      pipe->delete_rasterizer_state(pipe, keep.rast);
      pipe->delete_rasterizer_state(pipe, keep.rast_scissor);
      pipe->delete_vertex_elements_state(pipe, keep.velem);
      pipe_resource_reference(&keep.vbuf, NULL);
      keep.vs = keep.fs = NULL;
   }
   keep.busy = false;
   keep.on = 0;
   keep.device = NULL;
}

#endif /* part 2 */
