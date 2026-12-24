/*
 * air71 (ios-sweet, 2026-12-24): what a heavy frame is made of. Included by sweet_air_sharp.h before its last part; it changes nothing.
 *
 * Round 90, by hand: of 21,900 refreshes 457 were missed because the GPU was late, more than those for the processor (305). In those seconds
 * the GPU works all the time (0217: 906 to 995 ms of 1000) and a frame takes it 16 to 19 ms: some five passes of the whole screen, one of them
 * up to 13 ms. The kernel says which size a pass has and how long it took (0174, 0217), but not what is drawn in it.
 *
 * So now and then the command buffer after a heavy one (four passes of the whole screen or more) is written down whole as CoreAnimation asks
 * for it: its passes, and for each draw the name of its pipeline, how many screens it covers (its triangles, cut to the scissor) and
 * whether it is drawn over what is there ("+") or in its place ("="; "#" when it says over but its colour hides everything, air74: what
 * lies below such a draw is drawn for nothing). Beside a picture of 0.4 screens and more its Metal pixel format ("~80"), which says whether
 * it can have an alpha at all. Beside a pass that began with a kept picture (air65): how many draws
 * and screens of it that spared. The time is the kernel's (mach_absolute_time), so its lines on slow chains can be put beside it.
 *
 * One frame every 3 seconds, 240 a boot, only in the window server; it reads the vertices of that frame once more, some 20 us a draw.
 * Off with "air_frames=0" in /var/sweet/air.args.
 */

#define FRAME_PASSES 48
#define FRAME_DRAWS 256
#ifndef FRAME_LARGE
#define FRAME_LARGE 4                         /* passes of the whole screen that make a frame a heavy one */
#define FRAME_EVERY UINT64_C(3000000000)      /* ns */
#endif
#define FRAME_MOST 240

static struct {
   int on;                                    /* 0 not asked yet, 1 on, -1 off */
   bool writing;                              /* this command buffer is written down */
   unsigned large, said;
   uint64_t next_at;
   const struct rwa_texture *to;              /* the pass being drawn */

   unsigned passes, draws, lost;
   struct {
      unsigned w, h, first, kept;
      float spared;
   } pass[FRAME_PASSES];
   struct {
      char name[36];
      float screens;
      char how;
      uint16_t format;                        /* of the picture a large draw shows */
   } draw[FRAME_DRAWS];
   struct keep_run note;
} frame;

static uint64_t
frame_clock(void)
{
#ifdef SWEET_IOS
   return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
   return os_time_get_nano();
#endif
}

static bool
frame_is_on(void)
{
   if (frame.on == 0) {
      char text[1024] = "";
      FILE *f = fopen("/var/sweet/air.args", "r");

      if (f != NULL) {
         text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
         fclose(f);
      }
      frame.on = strstr(text, "air_frames=0") != NULL ? -1 : 1;
#ifdef SWEET_IOS
      if (strncmp(getprogname(), "backboardd", 10) != 0)
         frame.on = -1;
#endif
   }
   return frame.on > 0;
}

/* pixels of the target that a draw's triangles cover, each cut to the scissor by its box; negative: not known */
static float
frame_covers(const struct rwa_render *render, const struct rwa_draw *draw, bool *solid)
{
   struct keep_shape shape;
   int64_t low = 0;
   float x0 = 0, y0 = 0, x1 = (float)draw->color[0]->shape.width, y1 = (float)draw->color[0]->shape.height, sum = 0;
   size_t left = 0;
   const uint8_t *matrix = sharp_constants(draw, 2, &left);

   if (render->generated_vertex || render->vstate.count == 0 || matrix == NULL || left < sizeof(shape.matrix) ||
       (draw->primitive != 3 && draw->primitive != 4))
      return -1.0f;
   memset(&shape, 0, sizeof(shape));
   shape.position = shape.colour = -1;
   frame.note.at = 0;
   frame.note.w = draw->color[0]->shape.width;
   frame.note.h = draw->color[0]->shape.height;
   if (keep_note_vertices(&frame.note, 0, render, draw, &shape, &low) != NULL || shape.vertices == NULL || shape.position < 0)
      return -1.0f;
   *solid = keep_is_opaque(render, &shape);
   memcpy(shape.matrix, matrix, sizeof(shape.matrix));
   shape.has_matrix = true;
   if (draw->scissor != NULL) {
      x0 = (float)draw->scissor[0];
      y0 = (float)draw->scissor[1];
      x1 = MIN2(x1, x0 + (float)draw->scissor[2]);
      y1 = MIN2(y1, y0 + (float)draw->scissor[3]);
   }
   for (unsigned i = 0; i + 2 < draw->vertex_count; i += draw->primitive == 3 ? 3 : 1) {
      float p[3][3];

      if (!keep_vertex(&frame.note, draw, &shape, i, p[0]) || !keep_vertex(&frame.note, draw, &shape, i + 1, p[1]) ||
          !keep_vertex(&frame.note, draw, &shape, i + 2, p[2]))
         continue;

      const float bx0 = MIN3(p[0][0], p[1][0], p[2][0]), bx1 = MAX3(p[0][0], p[1][0], p[2][0]);
      const float by0 = MIN3(p[0][1], p[1][1], p[2][1]), by1 = MAX3(p[0][1], p[1][1], p[2][1]);
      const float box = (bx1 - bx0) * (by1 - by0), w = MIN2(bx1, x1) - MAX2(bx0, x0), h = MIN2(by1, y1) - MAX2(by0, y0);

      if (box > 0 && w > 0 && h > 0)
         sum += 0.5f * fabsf((p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1])) * (w * h / box);
   }
   return sum;
}

/* the pass that ends: whether it began with a kept picture */
static void
frame_pass_ends(void)
{
   if (frame.writing && frame.passes > 0 && keep.open && keep.best >= 0 && keep.color[0] == frame.to) {
      const struct keep_run *run = &keep.kept[keep.best].run;

      if (run->draws > 0) {
         frame.pass[frame.passes - 1].kept = run->draws;
         frame.pass[frame.passes - 1].spared = run->layers[run->draws - 1];
      }
   }
}

/* a draw as CoreAnimation asks for it */
static void
frame_look(const struct rwa_render *render, const struct rwa_draw *draw)
{
   const struct rwa_texture *to = draw->color[0];

   if (!frame_is_on())
      return;
   if (to != frame.to) {
      frame_pass_ends();
      frame.to = to;
      frame.large += (uint64_t)to->shape.width * to->shape.height >= SHARP_SCREEN;
      if (frame.writing) {
         if (frame.passes < FRAME_PASSES) {
            frame.pass[frame.passes].w = to->shape.width;
            frame.pass[frame.passes].h = to->shape.height;
            frame.pass[frame.passes].first = frame.draws;
            frame.pass[frame.passes].kept = 0;
            frame.pass[frame.passes].spared = 0;
         }
         frame.passes++;
      }
   }
   if (!frame.writing)
      return;
   if (frame.passes > FRAME_PASSES || frame.draws >= FRAME_DRAWS) {
      frame.lost++;
      return;
   }

   const char *name = render->sweet_label;
   const char *last = strrchr(name, '.');
   bool solid = false;
   const float covers = frame_covers(render, draw, &solid);

   name = last != NULL ? last + 1 : name;
   if (strncmp(name, "PBGRA", 5) == 0)
      name += 5;
   snprintf(frame.draw[frame.draws].name, sizeof(frame.draw[0].name), "%s", name[0] ? name : "no name");
   frame.draw[frame.draws].screens = covers < 0 ? -1.0f : covers / (750.0f * 1670.0f);
   frame.draw[frame.draws].how = render->shape.color_blend_count == 0 || !render->shape.color_blend[0].blending_enabled ? '=' : solid ? '#' : '+';
   frame.draw[frame.draws].format = 0;
   if (frame.draw[frame.draws].screens >= 0.4f && draw->fragment.texture_count > 0 && draw->fragment.textures[0] != NULL)
      frame.draw[frame.draws].format = (uint16_t)draw->fragment.textures[0]->shape.pixel_format;
   frame.draws++;
}

static void
frame_write(uint64_t t)
{
   const unsigned passes = MIN2(frame.passes, FRAME_PASSES);
   float all = 0, spared = 0;

   for (unsigned i = 0; i < frame.draws; i++)
      all += MAX2(frame.draw[i].screens, 0.0f);
   for (unsigned p = 0; p < passes; p++)
      spared += frame.pass[p].spared;
   keep_say("air71: frame %u, sent at %llu us: %u passes, %u draws, %.1f screens asked for, %.1f spared%s", frame.said,
            (unsigned long long)(t / 1000), frame.passes, frame.draws + frame.lost, all, spared, frame.lost ? " (not all written)" : "");
   for (unsigned p = 0; p < passes; p++) {
      const unsigned end = p + 1 < passes ? frame.pass[p + 1].first : frame.draws;
      char text[420];
      size_t at = 0;
      float sum = 0;

      for (unsigned i = frame.pass[p].first; i < end; i++)
         sum += MAX2(frame.draw[i].screens, 0.0f);
      text[0] = '\0';
      for (unsigned i = frame.pass[p].first; i < end;) {
         unsigned n = 1;
         float s = MAX2(frame.draw[i].screens, 0.0f);

         while (i + n < end && strcmp(frame.draw[i + n].name, frame.draw[i].name) == 0 && frame.draw[i + n].how == frame.draw[i].how &&
                frame.draw[i + n].format == frame.draw[i].format)
            s += MAX2(frame.draw[i + n++].screens, 0.0f);

         char one[96], times[16] = "", format[12] = "";

         if (n > 1)
            snprintf(times, sizeof(times), "%ux", n);

         if (frame.draw[i].format != 0)
            snprintf(format, sizeof(format), "~%u", frame.draw[i].format);

         const int len = snprintf(one, sizeof(one), " %s%s%c%.2f%s", times, frame.draw[i].name, frame.draw[i].how, s, format);

         if (at + (size_t)len >= sizeof(text)) {
            keep_say("air71:  %u.%u |%s", frame.said, p, text);
            at = 0;
         }
         memcpy(text + at, one, (size_t)len + 1);
         at += (size_t)len;
         i += n;
      }
      keep_say("air71:  %u.%u %ux%u, %.2f screens, kept %u draws %.1f |%s", frame.said, p, frame.pass[p].w, frame.pass[p].h, sum,
               frame.pass[p].kept, frame.pass[p].spared, text);
   }
}

/* a command buffer ends (rwa_flush_seq; before sweet_keep_stops, whose last pass it asks about) */
static void
sweet_frame_ends(void)
{
   if (frame.on <= 0 || frame.to == NULL)
      return;

   const uint64_t t = frame_clock();
   const bool heavy = frame.large >= FRAME_LARGE;

   frame_pass_ends();
   if (frame.writing) {
      frame.writing = false;
      if (heavy) {
         frame_write(t);
         frame.said++;
         frame.next_at = t + FRAME_EVERY;
      }
   } else if (heavy && t >= frame.next_at && frame.said < FRAME_MOST) {
      frame.writing = true;                   /* the next one */
      frame.passes = frame.draws = frame.lost = 0;
   }
   frame.to = NULL;
   frame.large = 0;
}
