/*
 * air67 (ios-sweet, 2026-12-23): a backdrop whose blur has all but gone is drawn at full size. Included by the library's air_metal.c
 * (patch-air.py, air65_mesa) after the second part of sweet_air_keep.h, whose pipelines and held draws it uses.
 *
 * What it is for. While a blur of the whole screen comes or goes (App Library to home, the notification centre, an app opened from
 * a folder), CoreAnimation copies what is on the screen at a quarter of its size, blurs the copy, colours it and draws it back over
 * the screen. When the blur is very small it still does all of that, so that for the last 20 to 25 frames, some 0.4 s, the whole
 * screen is a picture of 188x418 pixels stretched over 750x1670: icons and text are coarse ("sgranati"), then sharp all at once
 * when the animation ends (Luca, 23 December, with a photo). Telling CoreAnimation to copy at full size had no effect (air61, air64:
 * the number is written where it is read from, and nothing changes; rounds 85 and 86).
 *
 * What is done. The passes are recognised by what they are made of, and CoreAnimation goes on drawing them as before:
 *
 *    1  750x1670  the screen, up to the backdrop
 *    2  190x420   "Tds4": the screen copied, four pixels to one, a pixel of border on each side; then plain fills (the border)
 *    3  190x420   "Tsb3": that copy with the smallest of the blurs; then its colours ("Tcim", "Tc4b", ...: no picture, the target read)
 *    4  750x1670  the result of 3 drawn over the screen, then what is above the backdrop
 *
 * Before the first draw of 4 the screen is painted into a picture of the library's own, k times as large as the copy, pixel for
 * pixel; the fills of 2 and the colours of 3, which are held for it, are drawn into it as they were into the copy, k times as large;
 * and in 4 it is taken wherever the result of 3 would have been. The same coordinates fall on the same places: only the blur, a sigma
 * of at most 3.1 pixels of the screen, is gone.
 *
 * When. Only with the smallest blur ("Tsb3", a sigma of at most 0.775 pixels of the copy). A wider one just before it means that the
 * backdrop is going: the first two frames of the smallest are left as they are, so that the step from blurred to sharp is a small one.
 *
 * How it stays right.
 *  - Where the copy's pixels are on the screen is read from the vertices of the draw that makes it, and the picture is compared with
 *    the copy itself on the phone, once: strips of both read back, averaged k by k, at 25 displacements. Wrong: corrected, or off.
 *  - Anything not known (another draw in 2 that is not a plain one, a shader in 4 that asks for the texture's size or its texels by
 *    number, a sampler that counts in pixels, the screen drawn into between 2 and 4) and the frame is CoreAnimation's own.
 *  - Nothing outlives the command buffer: what is held is held between passes 2 and 4 of one.
 *
 * It costs two draws of the whole screen in those frames, about 1.5 ms of the GPU's 16.7, and a picture and its scratch of 5 MB each,
 * given back after two minutes without use. Off with "air_grain=0" in /var/sweet/air.args or the abtest token "nograin". In the window
 * server only. It says "air67" lines in sweetair.log.
 *
 * air68 (2026-12-24): only the textures a shader asks for count (sharp_reads). air67 also looked at those left bound by the draw before,
 * and so refused nearly every backdrop it was made for (round 87).
 */

#ifndef SHARP_SCREEN
#define SHARP_SCREEN 600000                   /* pixels of the smallest picture taken for the screen */
#endif
#define SHARP_HELD 8                          /* draws of passes 2 and 3, after their first */
#define SHARP_AFTER (UINT64_C(250000000))     /* ns after a wider blur within which the backdrop is taken to be going */
#define SHARP_LEFT 2                          /* frames of the smallest blur left as they are then */
#define SHARP_APART (UINT64_C(120000000))     /* ns between two frames of one animation, at most */
#define SHARP_IDLE (UINT64_C(120000000000))   /* ns without use after which the pictures are given back */
#define SHARP_AWAY 2                          /* displacements compared, each way */

enum { SHARP_NOTHING, SHARP_COPIED, SHARP_BLURRED, SHARP_READY };

static struct {
   int on;                                    /* 0 not asked yet, 1 on, -1 off */
   bool busy;
   struct rwa_device *device;

   /* the passes of this frame */
   int step;
   struct rwa_texture *source, *copy, *blurred;
   unsigned k;                                /* the screen's pixels to one of the copy, each way */
   int from[2];                               /* where the copy's first pixel begins on the screen */
   bool sure;                                 /* ... from its vertices */
   struct keep_held held[SHARP_HELD];
   unsigned holding, of_copy;                 /* ... how many of them are pass 2's */

   /* the picture, and what stands for CoreAnimation's second attachment */
   struct rwa_texture *picture, *scratch;
   void *fs;                                  /* paints it: for this source, these k and from */
   unsigned fs_size[2], fs_k;
   int fs_from[2];
   struct keep_run note;                      /* the vertices of a draw, read once */

   /* the animation */
   uint64_t wide_at, tiny_at, used_at;
   unsigned run, left;

   /* checked on the phone, a quarter and a half apart */
   struct {
      int nudge[2];
      unsigned looks;
      bool done;
   } check[2];

   /* said */
   uint64_t said_at, ns;
   unsigned n_sharp, n_left, n_draws, n_refused, shown, no_said, failed;
} sharp;

static bool
sharp_is_on(struct rwa_device *device)
{
   if (sharp.on == 0) {
      const char *phase = getenv("SWEET_AB_PHASE");
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
         fclose(f);
      }
      sharp.on = strstr(text, "air_grain=0") != NULL || (phase != NULL && strstr(phase, "nograin") != NULL) ? -1 : 1;
#ifdef SWEET_IOS
      if (strncmp(getprogname(), "backboardd", 10) != 0)
         sharp.on = -1;
#endif
      sharp.device = device;
      keep_say("air67 (as of air68): a backdrop whose blur has all but gone is drawn %s", sharp.on > 0 ? "at full size" : "as CoreAnimation asks");
   }
   return sharp.on > 0 && sharp.device == device;
}

static void
sharp_drop(void)
{
   sharp.step = SHARP_NOTHING;
   sharp.source = sharp.copy = sharp.blurred = NULL;
   sharp.holding = 0;
}

/* why a frame that could have been sharp is not, 24 times a boot */
static void sharp_no(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
sharp_no(const char *fmt, ...)
{
   char text[400];
   va_list ap;

   sharp.n_refused++;
   if (sharp.no_said < 24) {
      sharp.no_said++;
      va_start(ap, fmt);
      vsnprintf(text, sizeof(text), fmt, ap);
      va_end(ap);
      keep_say("air67: left as it is: %s", text);
   }
   sharp_drop();
}

/* two textures that show the same memory */
static bool
sharp_same(const struct rwa_texture *a, const struct rwa_texture *b)
{
   return a != NULL && b != NULL && (a == b || a->res == b->res || (a->sweet_air44_id != 0 && a->sweet_air44_id == b->sweet_air44_id));
}

/* the i-th thing a draw's fragment stage is made with, if it is a texture. What the shader does not ask for does not count: an
 * encoder keeps its textures from draw to draw, so that a plain fill still has the picture of the draw before it (round 87: every
 * backdrop with colours was taken for one that samples its copy once more, and left as it was) */
static struct rwa_texture *
sharp_reads(const struct rwa_render *render, const struct rwa_draw *draw, unsigned i)
{
   const struct air_resource *r = &render->finfo.resources[i];

   return r->kind == AIR_RESOURCE_TEXTURE && r->index < draw->fragment.texture_count ? draw->fragment.textures[r->index] : NULL;
}

static bool
sharp_samples(const struct rwa_render *render, const struct rwa_draw *draw, const struct rwa_texture *t)
{
   for (unsigned i = 0; i < render->finfo.num_resources; i++) {
      if (sharp_same(sharp_reads(render, draw, i), t))
         return true;
   }
   return false;
}

static bool
sharp_is_plain(const struct rwa_texture *t)
{
   return t != NULL && t->shape.type == RWA_TYPE_2D && t->res->nr_samples <= 1 && t->res->last_level == 0 && t->layers <= 1 &&
          t->shape.width <= 4096 && t->shape.height <= 4096;
}

/* k, if a picture of w by h pixels is a copy of `screen` at a k-th of its size with a pixel of border on each side; or 0 */
static unsigned
sharp_shrunk(const struct rwa_texture *screen, unsigned w, unsigned h)
{
   for (unsigned k = 4; k >= 2; k /= 2) {
      if (w == DIV_ROUND_UP(screen->shape.width, k) + 2 && h == DIV_ROUND_UP(screen->shape.height, k) + 2)
         return k;
   }
   return 0;
}

/*
 * Where the target's first pixel begins in `source`, in the source's pixels, from the draw's own vertices: attribute 0 through the
 * matrix in constant buffer 2 is where a vertex is, attribute 1 where in the picture. `text`: what they say, for the log.
 */
static bool
sharp_where(const struct rwa_render *render, const struct rwa_draw *draw, const struct rwa_texture *source, unsigned k, int from[2],
            char *text, size_t size)
{
   const struct rwa_vertex_state *vst = &render->vstate;
   struct keep_shape shape;
   int64_t low = 0;
   int uv = -1;
   unsigned at = 0;

   snprintf(text, size, "no vertices of its own");
   if (render->generated_vertex || vst->count == 0 || draw->vertex_count < 3)
      return false;
   memset(&shape, 0, sizeof(shape));
   shape.position = shape.colour = -1;
   sharp.note.at = 0;
   sharp.note.w = draw->color[0]->shape.width;
   sharp.note.h = draw->color[0]->shape.height;

   const char *no = keep_note_vertices(&sharp.note, 0, render, draw, &shape, &low);

   if (no != NULL || shape.vertices == NULL || shape.position < 0) {
      snprintf(text, size, "%s", no != NULL ? no : "no position");
      return false;
   }
   /* attribute 1, among those that lie with the position */
   int with = -1;

   for (unsigned e = 0; e < vst->count; e++) {
      if (vst->attribute[e] == 0)
         with = (int)vst->element[e].vertex_buffer_index;
   }
   for (unsigned e = 0; e < vst->count; e++) {
      if ((int)vst->element[e].vertex_buffer_index != with)
         continue;
      if (vst->attribute[e] == 1 && vst->element[e].src_format == PIPE_FORMAT_R32G32_FLOAT)
         uv = (int)at;
      at += util_format_get_blocksize(vst->element[e].src_format);
   }
   if (draw->vertex.buffer_count > 2 && draw->vertex.buffers[2] != NULL && draw->vertex.buffers[2]->map != NULL &&
       !draw->vertex.buffers[2]->sweet_gpu_writes) {
      const struct rwa_buffer *b = draw->vertex.buffers[2];
      const size_t offset = draw->vertex_buffer_table != NULL && draw->vertex_buffer_table_count > 2 &&
                            draw->vertex_buffer_table[2].buffer != NULL ? draw->vertex_buffer_table[2].offset : 0;

      if (offset <= b->size && b->size - offset >= sizeof(shape.matrix)) {
         memcpy(shape.matrix, (const uint8_t *)b->map + offset, sizeof(shape.matrix));
         shape.has_matrix = true;
      }
   }
   if (uv < 0 || !shape.has_matrix) {
      snprintf(text, size, "%u attributes, %s", vst->count, uv < 0 ? "no place in the picture among them" : "no matrix");
      return false;
   }

   /* the two vertices farthest from each other */
   float a[3], b[3], ta[2] = { 0 }, tb[2] = { 0 };
   unsigned last = 0;
   float far_ = 0;

   if (!keep_vertex(&sharp.note, draw, &shape, 0, a)) {
      snprintf(text, size, "its first vertex is nowhere");
      return false;
   }
   for (unsigned i = 1; i < MIN2(draw->vertex_count, 96u); i++) {
      if (!keep_vertex(&sharp.note, draw, &shape, i, b))
         continue;

      const float d = MIN2(fabsf(b[0] - a[0]), fabsf(b[1] - a[1]));

      if (d > far_) {
         far_ = d;
         last = i;
      }
   }
   if (far_ < 8.0f || !keep_vertex(&sharp.note, draw, &shape, last, b)) {
      snprintf(text, size, "its vertices are in one place");
      return false;
   }

   const unsigned va = shape.indices != NULL ? ((const uint16_t *)shape.indices)[0] : 0;
   const unsigned vb = shape.indices != NULL ? ((const uint16_t *)shape.indices)[last] : last;

   memcpy(ta, shape.vertices + (size_t)va * shape.each + uv, sizeof(ta));
   memcpy(tb, shape.vertices + (size_t)vb * shape.each + uv, sizeof(tb));
   snprintf(text, size, "vertices %.2f,%.2f (picture %.5f,%.5f) and %.2f,%.2f (picture %.5f,%.5f)", a[0], a[1], ta[0], ta[1], b[0], b[1],
            tb[0], tb[1]);
   for (unsigned i = 0; i < 2; i++) {
      const float whole = (float)(i == 0 ? source->shape.width : source->shape.height);
      float scale = (tb[i] - ta[i]) / (b[i] - a[i]), begin;

      if (fabsf(scale * whole - (float)k) < 0.05f * k) {          /* the picture from 0 to 1 */
         begin = ta[i] * whole - a[i] * scale * whole;
      } else if (fabsf(scale - (float)k) < 0.05f * k) {           /* ... in its pixels */
         begin = ta[i] - a[i] * scale;
      } else {
         return false;
      }
      from[i] = (int)lrintf(begin);
      if (fabsf(begin - (float)from[i]) > 0.3f || from[i] < -4 * (int)k || from[i] > 0)
         return false;
   }
   return true;
}

/* ---- the picture ---- */

static void
sharp_give_back(void)
{
   const bool was = sharp.busy;

   sharp.busy = true;
   if (sharp.picture != NULL)
      rwa_texture_destroy(sharp.picture);
   if (sharp.scratch != NULL)
      rwa_texture_destroy(sharp.scratch);
   sharp.picture = sharp.scratch = NULL;
   sharp.busy = was;
}

static struct rwa_texture *
sharp_texture(unsigned format, unsigned w, unsigned h)
{
   const struct rwa_texture_shape shape = {
      .pixel_format = format, .type = RWA_TYPE_2D, .width = w, .height = h, .depth = 1, .array_length = 1, .mip_levels = 1,
      .sample_count = 1, .usage = RWA_USAGE_SHADER_READ | RWA_USAGE_RENDER_TARGET };
   char why[200] = "";
   struct rwa_texture *t = texture_of_shape(sharp.device, &shape, NULL, why, sizeof(why));

   if (t == NULL)
      keep_say("air67: no texture of %ux%u, format %u: %s", w, h, format, why);
   return t;
}

/* the fragment stage that paints it: each pixel is the screen's, `from` away, the screen's edges drawn out */
static bool
sharp_stage(const struct rwa_texture *source, const int from[2])
{
   struct pipe_context *pipe = sharp.device->pipe;
   const unsigned w = source->shape.width, h = source->shape.height;
   char why[200] = "";

   if (sharp.fs != NULL && sharp.fs_size[0] == w && sharp.fs_size[1] == h && sharp.fs_k == sharp.k && sharp.fs_from[0] == from[0] &&
       sharp.fs_from[1] == from[1])
      return true;
   if (sharp.fs != NULL)
      pipe->delete_fs_state(pipe, sharp.fs);
   sharp.fs = NULL;

   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, sharp.device->nir_options, "sweet sharp");
   nir_variable *out = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "color");
   nir_variable *pos = nir_variable_create(b.shader, nir_var_system_value, glsl_vec4_type(), "position");

   out->data.location = FRAG_RESULT_DATA0;
   pos->data.location = SYSTEM_VALUE_FRAG_COORD;
   b.shader->info.fs.origin_upper_left = true;

   nir_def *at = nir_iadd(&b, nir_f2i32(&b, nir_trim_vector(&b, nir_load_var(&b, pos), 2)), nir_imm_ivec2(&b, from[0], from[1]));

   at = nir_imin(&b, nir_imax(&b, at, nir_imm_ivec2(&b, 0, 0)), nir_imm_ivec2(&b, (int)w - 1, (int)h - 1));

   nir_tex_instr *tex = nir_tex_instr_create(b.shader, 2);

   tex->op = nir_texop_txf;
   tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
   tex->dest_type = nir_type_float32;
   tex->coord_components = 2;
   tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, at);
   tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_lod, nir_imm_int(&b, 0));
   nir_def_init(&tex->instr, &tex->def, 4, 32);
   nir_builder_instr_insert(&b, &tex->instr);
   nir_store_var(&b, out, &tex->def, 0xf);
   b.shader->info.num_textures = 1;
   BITSET_SET(b.shader->info.textures_used, 0);
   BITSET_SET(b.shader->info.textures_used_by_txf, 0);
   b.shader->num_outputs = 1;
   sharp.fs = make_stage_cso(sharp.device, b.shader, NULL, why, sizeof(why));
   ralloc_free(b.shader);
   if (sharp.fs == NULL) {
      keep_say("air67: the stage that paints the picture was not made (%s): off", why);
      sharp.on = -1;
      return false;
   }
   sharp.fs_size[0] = w;
   sharp.fs_size[1] = h;
   sharp.fs_k = sharp.k;
   sharp.fs_from[0] = from[0];
   sharp.fs_from[1] = from[1];
   return true;
}

/* the screen painted into the picture, which begins a pass of `colors` attachments that the held draws go on with */
static bool
sharp_paint(unsigned colors)
{
   struct rwa_texture *into[2] = { sharp.picture, sharp.scratch };
   struct rwa_draw pass = { .color = into, .color_count = colors, .sweet_clear_mask = colors > 1 ? 2 : 0 };
   struct keep_run *whole = &sharp.note;
   const int *nudge = sharp.check[sharp.k == 4].nudge;
   const int from[2] = { sharp.from[0] + nudge[0], sharp.from[1] + nudge[1] };

   if (!keep_quad(sharp.device) || !sharp_stage(sharp.source, from))
      return false;

   /* (keep_paint: one rectangle, all of it, through our stage in place of its own) */
   whole->w = sharp.picture->shape.width;
   whole->h = sharp.picture->shape.height;
   whole->rect[0] = (struct keep_rect){ 0, 0, (int)whole->w, (int)whole->h };
   whole->covered[0] = 1;

   void *own = keep.fs;

   keep.fs = sharp.fs;
   const bool painted = keep_paint(sharp.device, &pass, whole, 1, sharp.source);
   keep.fs = own;
   return painted;
}

/* ---- compared with the copy, once ---- */

/* the mean difference of a channel between the picture, averaged k by k, and the copy, at each displacement; false: not to be had */
static bool
sharp_compare(float err[2 * SHARP_AWAY + 1][2 * SHARP_AWAY + 1])
{
   enum { STRIPS = 5, AWAY = SHARP_AWAY, ROWS = 2 * SHARP_AWAY + 1 };
   const unsigned k = sharp.k, w = sharp.copy->shape.width, h = sharp.copy->shape.height;
   const size_t wide = (size_t)w * k * 4;
   uint8_t *large = malloc(wide * k * ROWS), *small = malloc((size_t)w * 4);
   uint16_t *mean = malloc((size_t)w * ROWS * 3 * sizeof(*mean));
   char why[200] = "";
   bool read = large != NULL && small != NULL && mean != NULL && h > 4 * STRIPS;
   unsigned n = 0;

   for (unsigned y = 0; y < ROWS; y++) {
      for (unsigned x = 0; x < ROWS; x++)
         err[y][x] = 0;
   }
   for (unsigned s = 0; read && s < STRIPS; s++) {
      const unsigned r = h * (2 * s + 1) / (2 * STRIPS);
      const unsigned at[3] = { 0, (r - AWAY) * k, 0 }, size[3] = { w * k, ROWS * k, 1 }, at1[3] = { 0, r, 0 }, size1[3] = { w, 1, 1 };

      read = rwa_texture_read(sharp.picture, 0, 0, at, size, large, wide, why, sizeof(why)) == 0 &&
             rwa_texture_read(sharp.copy, 0, 0, at1, size1, small, (size_t)w * 4, why, sizeof(why)) == 0;
      if (!read)
         break;
      for (unsigned y = 0; y < ROWS; y++) {
         for (unsigned x = 0; x < w; x++) {
            unsigned sum[3] = { 0 };

            for (unsigned j = 0; j < k; j++) {
               const uint8_t *p = large + (size_t)(y * k + j) * wide + (size_t)x * k * 4;

               for (unsigned i = 0; i < k; i++) {
                  for (unsigned c = 0; c < 3; c++)
                     sum[c] += p[4 * i + c];
               }
            }
            for (unsigned c = 0; c < 3; c++)
               mean[(y * w + x) * 3 + c] = (uint16_t)(sum[c] * 16 / (k * k));
         }
      }
      for (unsigned x = AWAY + 2; x + AWAY + 2 < w; x++) {
         for (int dy = -AWAY; dy <= AWAY; dy++) {
            for (int dx = -AWAY; dx <= AWAY; dx++) {
               const uint16_t *m = mean + ((size_t)(dy + AWAY) * w + (size_t)((int)x + dx)) * 3;

               for (unsigned c = 0; c < 3; c++)
                  err[dy + AWAY][dx + AWAY] += fabsf((float)m[c] / 16.0f - (float)small[4 * x + c]);
            }
         }
         n += 3;
      }
   }
   for (unsigned y = 0; read && y < ROWS; y++) {
      for (unsigned x = 0; x < ROWS; x++)
         err[y][x] /= (float)MAX2(n, 1u);
   }
   if (!read)
      keep_say("air67: the picture could not be compared with the copy: %s", why);
   free(large);
   free(small);
   free(mean);
   return read;
}

/* the picture just painted against the copy: true if it can be used */
static bool
sharp_check(void)
{
   __typeof__(sharp.check[0]) *c = &sharp.check[sharp.k == 4];
   float err[2 * SHARP_AWAY + 1][2 * SHARP_AWAY + 1];
   const uint64_t t0 = os_time_get_nano();
   int best[2] = { 0, 0 };
   float most = 0;

   if (++c->looks > 6) {
      c->done = true;                         /* (six even pictures: nothing to tell by) */
      return true;
   }
   if (!sharp_compare(err)) {
      c->done = true;
      return sharp.sure;
   }

   const float here = err[SHARP_AWAY][SHARP_AWAY];

   for (int y = -SHARP_AWAY; y <= SHARP_AWAY; y++) {
      for (int x = -SHARP_AWAY; x <= SHARP_AWAY; x++) {
         const float e = err[y + SHARP_AWAY][x + SHARP_AWAY];

         most = MAX2(most, e);
         if (e < err[best[1] + SHARP_AWAY][best[0] + SHARP_AWAY]) {
            best[0] = x;
            best[1] = y;
         }
      }
   }

   const float least = err[best[1] + SHARP_AWAY][best[0] + SHARP_AWAY];
   const char *said;
   bool right = true;

   if (most < 1.5f) {
      said = "too even a picture to tell";
      right = sharp.sure;
   } else if (least < 0.7f * here && here > 1.0f) {
      /* the mean at `best` of the picture is the copy's pixel: the picture is to begin that much later on the screen */
      c->nudge[0] += best[0] * (int)sharp.k;
      c->nudge[1] += best[1] * (int)sharp.k;
      said = c->looks < 4 ? "WRONG: moved there, looked at again next time" : "WRONG again: off from now on";
      right = false;
      if (c->looks >= 4)
         sharp.on = -1;
   } else if (here > 14.0f && here > 0.6f * most) {
      said = "NOT the same picture: off from now on";
      right = false;
      sharp.on = -1;
   } else {
      said = "right";
      c->done = true;
   }
   keep_say("air67: the picture of %ux%u against the copy of %ux%u: %.2f of 255 apart where it is, %.2f at the best place (%+d,%+d of the "
            "copy's pixels), %.2f at the worst: %s (%.1f ms)", sharp.picture->shape.width, sharp.picture->shape.height,
            sharp.copy->shape.width, sharp.copy->shape.height, here, least, best[0], best[1], most, said,
            (os_time_get_nano() - t0) / 1e6);
   return right;
}

/* ---- passes 2 to 4 ---- */

/* the smallest blur drawn once more: whether this frame is one to be sharp */
static bool
sharp_time(uint64_t t)
{
   if (sharp.run == 0 || t - sharp.tiny_at > SHARP_APART) {
      sharp.run = 0;
      sharp.left = sharp.wide_at != 0 && t - sharp.wide_at < SHARP_AFTER ? SHARP_LEFT : 0;
   }
   sharp.tiny_at = t;
   return ++sharp.run > sharp.left;
}

/* the screen painted into the picture, and the first `count` of the held draws over it */
static bool
sharp_draw(unsigned colors, unsigned count)
{
   bool fine = sharp_paint(colors);

   for (unsigned i = 0; fine && i < count; i++) {
      struct keep_held *h = &sharp.held[i];
      struct rwa_draw d = h->draw;
      struct rwa_texture *into[2] = { sharp.picture, sharp.scratch };
      float viewport[4];
      unsigned scissor[4];
      char why[256] = "";

      d.color = into;
      d.color_level = NULL;
      d.clear_color = NULL;
      d.sweet_clear_mask = 0;
      if (d.viewport != NULL) {
         for (unsigned c = 0; c < 4; c++)
            viewport[c] = d.viewport[c] * (float)sharp.k;
         d.viewport = viewport;
      }
      if (d.scissor != NULL) {
         for (unsigned c = 0; c < 4; c++)
            scissor[c] = MIN2(d.scissor[c], 65536u) * sharp.k;
         d.scissor = scissor;
      }
      fine = rwa_render_draw_now(h->render, &d, why, sizeof(why)) == 0;
      if (!fine)
         keep_say("air67: %s was refused at full size: %s", h->render->sweet_label, why);
   }
   return fine;
}

/* the screen is about to be drawn into again: its picture first */
static void
sharp_make(void)
{
   const unsigned w = sharp.copy->shape.width * sharp.k, h = sharp.copy->shape.height * sharp.k;
   const unsigned format = sharp.blurred->shape.pixel_format;
   unsigned colors = 1, second = 0;

   if (!sharp_time(os_time_get_nano())) {
      sharp.n_left++;
      sharp_drop();
      return;
   }
   for (unsigned i = 0; i < sharp.holding; i++) {
      const struct rwa_draw *d = &sharp.held[i].draw;

      if (d->color[0]->shape.pixel_format != format || d->color_count > 2 || (i > 0 && d->color_count != colors)) {
         sharp_no("%s goes into another format than the blur", sharp.held[i].render->sweet_label);
         return;
      }
      colors = d->color_count;
      if (colors > 1) {
         const unsigned f = d->color[1]->shape.pixel_format;

         if (i > 0 && f != second) {
            sharp_no("%s has another second attachment", sharp.held[i].render->sweet_label);
            return;
         }
         second = f;
      }
   }
   sweet_keep_ends();
   sharp.busy = true;
   if (sharp.picture != NULL && (sharp.picture->shape.pixel_format != format || sharp.picture->shape.width != w ||
                                 sharp.picture->shape.height != h || (colors > 1 && sharp.scratch != NULL &&
                                                                      sharp.scratch->shape.pixel_format != second)))
      sharp_give_back();
   if (sharp.picture == NULL)
      sharp.picture = sharp_texture(format, w, h);
   if (sharp.picture != NULL && colors > 1 && sharp.scratch == NULL)
      sharp.scratch = sharp_texture(second, w, h);

   bool fine = sharp.picture != NULL && (colors < 2 || sharp.scratch != NULL);

   /* (the copy is what pass 2 left: compared with the screen and pass 2's own draws, then painted anew) */
   if (fine && !sharp.check[sharp.k == 4].done)
      fine = sharp_draw(colors, sharp.of_copy) && sharp_check() && sharp.on > 0;
   if (fine)
      fine = sharp_draw(colors, sharp.holding);
   sharp.busy = false;
   sharp.used_at = os_time_get_nano();
   if (!fine) {
      if (sharp.check[sharp.k == 4].done && ++sharp.failed >= 8 && sharp.on > 0) {
         keep_say("air67: eight failures: off");
         sharp.on = -1;
      }
      sharp_drop();
      return;
   }
   sharp.holding = 0;
   sharp.step = SHARP_READY;
   sharp.n_sharp++;
}

/* a draw of pass 2 or 3 after the first: held for the picture */
static void
sharp_hold(struct rwa_render *render, const struct rwa_draw *draw)
{
   if (draw->color_count > 1 && draw->color[1] == NULL)
      sharp_no("%s has half an attachment", render->sweet_label);
   else if (keep_clears(draw, 0) || draw->depth != NULL || draw->color_count > 2)
      sharp_no("%s clears what is there, or has a depth", render->sweet_label);
   else if (sharp_samples(render, draw, sharp.source) || sharp_samples(render, draw, sharp.copy) || sharp_samples(render, draw, sharp.blurred))
      sharp_no("%s takes the copy again", render->sweet_label);
   else if (sharp.holding >= SHARP_HELD || !keep_take(&sharp.held[sharp.holding], render, draw))
      sharp_no("%s: more than can be held", render->sweet_label);
   else
      sharp.holding++;
}

/* follows the passes; what it learns from a draw is known before the draw is made */
static void
sharp_look(struct rwa_render *render, const struct rwa_draw *draw)
{
   struct rwa_texture *to = draw->color[0];
   const unsigned w = to->shape.width, h = to->shape.height;
   const char *label = render->sweet_label;

   if (sharp.step != SHARP_NOTHING && sharp_same(to, sharp.source)) {
      if (sharp.step == SHARP_BLURRED)
         sharp_make();                        /* pass 4 begins */
      else if (sharp.step == SHARP_COPIED)
         sharp_drop();                        /* the screen goes on: what was copied is no longer it */
      return;
   }
   if ((uint64_t)w * h >= SHARP_SCREEN || !sharp_is_plain(to)) {
      if (sharp.step != SHARP_NOTHING && (sharp_same(to, sharp.copy) || sharp_same(to, sharp.blurred)))
         sharp_drop();
      return;
   }

   if (sharp.step == SHARP_BLURRED && to == sharp.blurred) {
      sharp_hold(render, draw);
      return;
   }
   if (sharp.step == SHARP_COPIED && to != sharp.copy && sharp_samples(render, draw, sharp.copy)) {
      if (w != sharp.copy->shape.width || h != sharp.copy->shape.height)
         return;                              /* (something else made from the copy) */
      if (strstr(label, "Xm_Tsb3") != NULL) {
         sharp.blurred = to;
         sharp.of_copy = sharp.holding;
         sharp.step = SHARP_BLURRED;
      } else {
         if (strstr(label, "Xm_Tn") != NULL) {
            sharp.wide_at = os_time_get_nano();
            sharp.run = 0;
         }
         sharp_drop();
      }
      return;
   }

   /* a copy of the screen? */
   struct rwa_texture *screen = NULL;
   unsigned k = 0;

   for (unsigned i = 0; i < render->finfo.num_resources && screen == NULL; i++) {
      struct rwa_texture *t = sharp_reads(render, draw, i);

      if (sharp_is_plain(t) && (uint64_t)t->shape.width * t->shape.height >= SHARP_SCREEN && (k = sharp_shrunk(t, w, h)) != 0)
         screen = t;
   }
   if (screen != NULL) {
      const bool again = sharp.step == SHARP_COPIED && to == sharp.copy && screen == sharp.source;
      int from[2] = { -(int)k, -(int)k };
      char text[240];
      const bool sure = sharp_where(render, draw, screen, k, from, text, sizeof(text));

      if (!sure)
         from[0] = from[1] = -(int)k;
      if (sharp.shown < 4) {
         sharp.shown++;
         keep_say("air67: %ux%u copied to %ux%u by %s%s: %s: begins at %d,%d of the screen%s", screen->shape.width, screen->shape.height,
                  w, h, label, again ? " once more" : "", text, from[0], from[1], sure ? "" : " (assumed)");
      }
      if (again) {
         if (from[0] != sharp.from[0] || from[1] != sharp.from[1])
            sharp_no("the screen copied to two places");
         return;                              /* the picture shows all of the screen anyway */
      }
      sharp_drop();
      if (screen->res->format != PIPE_FORMAT_B8G8R8A8_UNORM && screen->res->format != PIPE_FORMAT_R8G8B8A8_UNORM)
         return;
      sharp.step = SHARP_COPIED;
      sharp.source = screen;
      sharp.copy = to;
      sharp.k = k;
      sharp.from[0] = from[0];
      sharp.from[1] = from[1];
      sharp.sure = sure;
      return;
   }
   if (sharp.step == SHARP_COPIED && to == sharp.copy)
      sharp_hold(render, draw);
   else if (sharp.step == SHARP_READY && sharp_same(to, sharp.blurred))
      sharp_drop();
}

/* a draw of pass 4 that takes the blurred copy: it takes the picture */
static bool
sharp_replace(struct rwa_render *render, const struct rwa_draw *draw, struct rwa_draw *with, struct rwa_texture **textures)
{
   bool pixels = render->sweet_loads[0].texels;

   if (draw->fragment.texture_count > KEEP_SLOTS)
      return false;
   for (unsigned i = 0; i < draw->fragment.sampler_count; i++)
      pixels |= draw->fragment.samplers[i] != NULL && draw->fragment.samplers[i]->sweet_pixels;
   for (unsigned i = 0; i < render->finfo.num_resources; i++) {
      const struct air_resource *r = &render->finfo.resources[i];

      pixels |= r->kind == AIR_RESOURCE_SAMPLER && r->inline_sampler && r->sampler.pixel_coord;
   }
   if (pixels) {
      sharp_no("%s asks for the copy's pixels by number", render->sweet_label);
      if (++sharp.failed >= 8) {              /* (the picture was painted for nothing) */
         keep_say("air67: eight pictures for nothing: off");
         sharp.on = -1;
      }
      return false;
   }
   for (unsigned i = 0; i < draw->fragment.texture_count; i++)
      textures[i] = sharp_same(draw->fragment.textures[i], sharp.blurred) ? sharp.picture : draw->fragment.textures[i];
   *with = *draw;
   with->fragment.textures = textures;
   sharp.n_draws++;
   return true;
}

static void
sharp_line(void)
{
   const uint64_t t = os_time_get_nano();

   if (sharp.picture != NULL && sharp.step == SHARP_NOTHING && t - sharp.used_at > SHARP_IDLE)
      sharp_give_back();
   if (sharp.said_at == 0)
      sharp.said_at = t;
   if (t - sharp.said_at < 10 * KEEP_SEC)
      return;
   if (sharp.n_sharp + sharp.n_left + sharp.n_refused != 0)
      keep_say("air67 %us: %u frames with their backdrop at full size (%u draws took it), %u left while the blur was going, %u refused; "
               "%.0f us each", (unsigned)((t - sharp.said_at) / KEEP_SEC), sharp.n_sharp, sharp.n_draws, sharp.n_left, sharp.n_refused,
               sharp.n_sharp ? sharp.ns / 1e3 / sharp.n_sharp : 0.0);
   sharp.said_at = t;
   sharp.ns = 0;
   sharp.n_sharp = sharp.n_draws = sharp.n_left = sharp.n_refused = 0;
}

static int
sweet_sharp_draw(struct rwa_render *render, const struct rwa_draw *draw, char *why, size_t why_size)
{
   if (sharp.busy || draw == NULL || render == NULL || draw->color == NULL || draw->color_count == 0 || draw->color[0] == NULL ||
       (draw->color_level != NULL && draw->color_level[0] != 0) || !sharp_is_on(render->device))
      return sweet_keep_draw(render, draw, why, why_size);

   const uint64_t t0 = os_time_get_nano();
   const unsigned made = sharp.n_sharp;

   sharp_line();
   sharp_look(render, draw);
   if (sharp.n_sharp != made)
      sharp.ns += os_time_get_nano() - t0;
   if (sharp.step == SHARP_READY && sharp_same(draw->color[0], sharp.source) && sharp_samples(render, draw, sharp.blurred)) {
      struct rwa_texture *textures[KEEP_SLOTS];
      struct rwa_draw with;

      if (sharp_replace(render, draw, &with, textures))
         return sweet_keep_draw(render, &with, why, why_size);
   }
   return sweet_keep_draw(render, draw, why, why_size);
}

/* the end of a command buffer, or something else that uses the context: nothing is held any longer */
static void
sweet_keep_stops(void)
{
   if (!sharp.busy && sharp.step != SHARP_NOTHING)
      sharp_drop();
   sweet_keep_ends();
}

/* before `thing`, a texture, a buffer, a pipeline or a sampler, changes or goes */
static void
sweet_sharp_touches(const void *thing)
{
   if (sharp.busy || sharp.step == SHARP_NOTHING || thing == NULL)
      return;

   bool uses = thing == sharp.source || thing == sharp.copy || thing == sharp.blurred;

   for (unsigned i = 0; i < sharp.holding && !uses; i++)
      uses = keep_uses(&sharp.held[i], thing);
   if (uses)
      sharp_drop();
}

static void
sweet_sharp_forgets(const struct rwa_device *device)
{
   if (sharp.device != device || sharp.on == 0)
      return;
   sharp_drop();
   sharp_give_back();
   if (sharp.fs != NULL) {
      device->pipe->bind_fs_state(device->pipe, NULL);
      device->pipe->delete_fs_state(device->pipe, sharp.fs);
      sharp.fs = NULL;
   }
   sharp.on = 0;
   sharp.device = NULL;
   sharp.run = 0;
   memset(sharp.check, 0, sizeof(sharp.check));
}
