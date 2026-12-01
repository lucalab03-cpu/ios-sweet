/*
 * ios-sweet: taken from HakiOS / Jesvi-iOS (https://github.com/jesvi-eulah/Jesvi-iOS, userland/src, MIT License,
 * Copyright (c) 2025-2026 the HakiOS authors; see NOTICE in this directory). Changes for ios-sweet are marked
 * "ios-sweet". The original text follows.
 */
/*
 * libredwood-gl.dylib: an OpenGL ES implementation behind iOS's EAGLContext, inside the window
 * server (backboardd; libredwood.dylib loads this when the image has it: build.sh GL=1).
 *
 * CoreAnimation's render server draws with Metal, or else with OpenGL ES, or else with its own
 * software rasterizer (CA::WindowServer::EAGLServer::renderer()). For OpenGL ES it makes an
 * EAGLContext of API 3 and asks six things of it, all of which are replaced here:
 *
 *   -initWithAPI:properties:   ours makes a context of the OpenGL ES library behind us
 *   -API                       3
 *   -setParameter:to:          noted
 *   -getMacroContextPrivate    a table of functions, called as entry(table[0], arguments...) at
 *                              the offsets of iOS's own OpenGLES (src/eagl_slots.txt); ours is
 *                              made by mkeagl.py: each entry counts the call and passes it on,
 *                              except the ones written by hand below (my_gl...)
 *   -texImageIOSurface:target:internalFormat:width:height:format:type:plane:invert:
 *                              the texture bound to `target` is to show what the IOSurface holds
 *   -attachImage:toCoreSurface:invertedRender:
 *                              the texture bound to the target ("image") is to BE the IOSurface:
 *                              what is drawn into it (it becomes a framebuffer's colour
 *                              attachment) is the screen; or it is a picture to be shown
 *
 * A GPU's driver does the last two by using the IOSurface's memory as the texture's, and so it
 * is done here where the library can (redwood_gl_surface_texture(); surface_shared()): nothing
 * is copied, and a frame's end waits for the GPU. Where it cannot (a software driver, a surface
 * the GPU cannot address, a picture to be turned over) the texture is an ordinary one, filled
 * from the IOSurface when that has changed (its seed) and read back into it when a frame ends
 * (glFlush, glFinish), with nothing but OpenGL ES calls. Either way this file does not know
 * what draws: the library is reached through its gl* functions and the functions of redwood_gl.h.
 *
 * Where CoreAnimation relies on iOS's library being what it is, this stands in between:
 * blue-first pixels into a texture called GL_RGBA (internal_format()), shaders that read
 * textures at coordinates in pixels (my_glShaderSource()), and draws made with no program
 * (plain_draw_begin()).
 *
 * What CoreAnimation asks of OpenGL ES is written down as it goes (the log lines "redwood-gl:"):
 * strings and limits it reads, texture formats and sizes, calls and triangles per frame. More
 * with the kernel's boot-args: gltrace=FIRST-LAST writes down every call of those frames (lines
 * "gl:"; with each draw what it is made of -- the texture, the first corners -- and after it a
 * pixel or two of the framebuffer; gltrace_lit=1: and how much of the framebuffer is not black);
 * gltrace_at=SECONDS does so for the first frame that long after the window server started,
 * gltrace_draws=N for the first frame after one of N or more draws (ios-sweet: was exactly N), gltrace_function=N[,K] for the frame
 * after the Kth draw CoreAnimation makes of its function N with no program, gltrace_frames=N for
 * N frames from any of them on; gltrace_place=X0,Y0,X1,Y1 writes down, of those frames, only the draws whose corners
 * reach into that rectangle, a line each (lines "gl-at:"; writing everything down is slow, and a
 * window server that is slow draws other frames), gltrace_look=1 adds the pixel each of them
 * left in the middle of itself; gltrace_shaders=1 writes down the text of the shaders of every
 * program a traced draw uses, the first time it draws, gltrace_uniforms=1 what every traced draw
 * gave its program, by the names the shaders use, gltrace_corners=N how many of a draw's corners
 * to write down (twelve by default); glcensus=1 keeps count of the draws CoreAnimation makes with no
 * program and of the functions it asks for in vain (see census_draw()); glshaders=1 writes down
 * the text of every shader, glshow=TEXTURE (or WxH, with glshow_part=W,H and glshow_zoom=N) puts that texture over the corner of the picture, glplain=0 leaves the
 * draws without a program alone, glskip=N[,N...] leaves out the draws of those programs (see skip_draw()), glcopy=1 copies every IOSurface as if the library could not
 * share one, glwait=1 waits for the GPU at the end of every frame and glwait=0 never (see
 * wait_for_frames), glfetch=0 keeps EXT_shader_framebuffer_fetch from CoreAnimation (see
 * fetch_offered), glgroup=0 leaves vibrant layers inside groups as they were (see group_draw_begin()), glprecision=0 leaves the shaders' "lowp" and "mediump" as they are (see all_highp), glenv=NAME=VALUE puts that into the environment for the library to find
 * (its own switches: FD_MESA_DEBUG=sysmem, say), vblur=0 blurs nothing whose radius varies and
 * vblur=2 paints such blurs by their masks instead (see vblur_on), glframes=1 writes a line for
 * every frame (see frame_end()).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOSurface/IOSurfaceRef.h>
#include <mach/mach_time.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <zlib.h>
#include <dlfcn.h>
#include <pthread.h>

#include "redwood_gl.h"
#include <fcntl.h>
/* ios-sweet: the log goes to /var/tmp/sweetgl.log (backboardd's stderr goes nowhere) */
static int gl_log_fd = 2;

/* ---- OpenGL ES: the types, the few names used here, the library's functions --------------------- */

typedef unsigned int GLenum, GLbitfield, GLuint;
typedef int GLint, GLsizei, GLfixed, GLclampx;
typedef unsigned char GLboolean, GLubyte;
typedef signed char GLbyte;
typedef short GLshort;
typedef unsigned short GLushort, GLhalf;
typedef float GLfloat, GLclampf;
typedef double GLdouble, GLclampd;
typedef char GLchar;
typedef void GLvoid;
typedef long GLintptr, GLsizeiptr;
typedef int64_t GLint64;
typedef uint64_t GLuint64;
typedef struct __GLsync *GLsync;
typedef void *GLeglImageOES;
typedef void (*GLDEBUGPROC)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar *, const void *);
typedef GLDEBUGPROC GLDEBUGPROCKHR;

#define GL_TRIANGLES                    0x0004
#define GL_TRIANGLE_STRIP               0x0005
#define GL_TRIANGLE_FAN                 0x0006
#define GL_UNPACK_ROW_LENGTH            0x0cf2
#define GL_UNPACK_ALIGNMENT             0x0cf5
#define GL_PACK_ROW_LENGTH              0x0d02
#define GL_PACK_ALIGNMENT               0x0d05
#define GL_TEXTURE_2D                   0x0de1
#define GL_UNSIGNED_BYTE                0x1401
#define GL_RGBA                         0x1908
#define GL_VENDOR                       0x1f00
#define GL_RENDERER                     0x1f01
#define GL_VERSION                      0x1f02
#define GL_EXTENSIONS                   0x1f03
#define GL_TEXTURE_BINDING_2D           0x8069
#define GL_BGRA                         0x80e1
#define GL_INFO_LOG_LENGTH              0x8b84
#define GL_COMPILE_STATUS               0x8b81
#define GL_LINK_STATUS                  0x8b82
#define GL_SHADING_LANGUAGE_VERSION     0x8b8c
#define GL_FRAGMENT_SHADER              0x8b30
#define GL_TEXTURE                      0x1702
#define GL_READ_FRAMEBUFFER             0x8ca8
#define GL_DRAW_FRAMEBUFFER             0x8ca9
#define GL_READ_FRAMEBUFFER_BINDING     0x8caa
#define GL_DRAW_FRAMEBUFFER_BINDING     0x8ca6
#define GL_COLOR_BUFFER_BIT             0x4000
#define GL_NEAREST                      0x2600
#define GL_LINEAR                       0x2601
#define GL_LINES                        0x0001
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE 0x8cd0
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME 0x8cd1
#define GL_COLOR_ATTACHMENT0            0x8ce0
#define GL_FRAMEBUFFER_COMPLETE         0x8cd5
#define GL_FRAMEBUFFER                  0x8d40
#define GL_SYNC_GPU_COMMANDS_COMPLETE   0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT      0x00000001

#define VBLUR_LEVELS    8               /* levels of a blur whose radius varies, the picture itself included */
#define VBLUR_CHAINS    6               /* ... such blurs kept track of at a time */

struct eagl;
static int eagl_tracing;                /* this frame's calls are written down (boot-arg gltrace=FIRST-LAST) */
static int frame_lines;                 /* boot-arg glframes=1: a line for every frame (see frame_end()) */
/* boot-arg glstats=1: the running frame line every 20 frames and the summary every 200 (A, 2026-11-14: off by default --
 * written from the render thread, they cost every 20th frame its time at 120 Hz; the first 40 frames and frame 30's
 * summary are still written for every boot) */
static int frame_stats;
static int latency_lines;               /* boot-arg touch_lat=1: when every frame began and ended (see frame_end()) */
static uint64_t slow_calls_us;          /* boot-arg glslow=US: a line for every call that takes longer (eagl_leave()) */
static uint64_t call_began_us;          /* (when the call in progress began) */
/*
 * fix46 (glargs glcause=1): which GL calls make the shim send work to the GPU (SUBMIT) or wait for it (WAIT_BO,
 * syncobj waits), counted per call in the summary; the shim also writes the call's name on each SUBMIT's jc line
 * (sweet_gl_call_name()). cause_phase names our own steps inside a call (span masks).
 */
static int cause_on, cause_tried;
static unsigned long long (*cause_submits)(void);
static void (*cause_waits)(unsigned long long out[3]);
static unsigned long long cause_submits0, cause_waits0[3];
static const char *volatile cause_phase;
static uint64_t now_us(void);
static void eagl_trace(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void eagl_trace_floats(const float *values, int count);
static void eagl_enter(struct eagl *e, unsigned offset);
static void eagl_leave(struct eagl *e, unsigned offset);
static long eagl_missing(void *context, unsigned offset);
#define EAGL_ENTER(context, offset)     eagl_enter(context, offset)
#define EAGL_LEAVE(context, offset)     eagl_leave(context, offset)

#define EAGL_GEN_DECLARATIONS
#include "eagl_gen.h"
static unsigned solid_clears;                   /* fix20: one-colour draws made clears (solid_clear) */
static unsigned fit_yes, fit_no[8];              /* fix27: draws into the display scissored, and why not */
#undef EAGL_GEN_DECLARATIONS

static void
say(const char *format, ...)
{
	char line[1024];
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = sizeof(line) - 1;
	}
	write(gl_log_fd, line, (size_t)n);
}

static void
eagl_trace(const char *format, ...)
{
	char line[512] = "gl: ";
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(line + 4, sizeof(line) - 4, format, ap) + 4;
	va_end(ap);
	write(gl_log_fd, line, n > (int)sizeof(line) - 1 ? sizeof(line) - 1 : (size_t)n);
}

static void
eagl_trace_floats(const float *values, int count)
{
	char line[512] = "gl:    ";
	int n = 7;

	for (int i = 0; i < count && i < 16 && n < 480; i++) {
		n += snprintf(line + n, sizeof(line) - (size_t)n, " %g", (double)values[i]);
	}
	line[n++] = '\n';
	write(gl_log_fd, line, (size_t)n);
}

static uint64_t
now_us(void)
{
	static mach_timebase_info_data_t base;

	if (base.denom == 0) {
		mach_timebase_info(&base);
	}
	return mach_absolute_time() * base.numer / base.denom / 1000;
}

/* ---- a context -------------------------------------------------------------------------------- */

#define SLOTS           0x440           /* entries of the table: more than iOS's has (checked below) */

/* (a vibrant layer inside a group: see group_draw_begin()) */
#define GROUP_TEXTURES  8192
enum { GROUP_NONE, GROUP_FRESH, GROUP_VIBRANT };
struct group_texture {
	uint8_t state;                  /* GROUP_FRESH: cleared, nothing drawn in it since; GROUP_VIBRANT: a vibrant layer's coverage */
	GLfloat colours[20];            /* ... and that layer's colour matrix */
};
static int group_vibrant_on = 1;        /* boot-arg glgroup=0 */
static unsigned group_covered, group_laid, group_flattened;    /* (glframes=1) this frame's */

/* A texture that stands for an IOSurface. */
struct image {
	GLuint texture;
	IOSurfaceRef surface;
	bool target;                    /* drawn into (attachImage) rather than shown (texImageIOSurface) */
	bool invert, drawn;
	bool shared;                    /* the texture is the surface's memory: nothing to copy */
	GLuint mirror;                  /* a texture that is the surface's memory, which the GPU copies the frame into (blit_targets) */
	bool wrapped;                   /* the surface is memory of somebody's with a surface made around it */
	bool alpha_first;               /* its pixels are opacity, blue, green, red in memory: see my_attachImage() */
	bool painted;                   /* something has been drawn into it (it is a target in fact, not only in name) */
	unsigned looked;                /* ... the frame in which that memory was last looked at, */
	uint64_t sum;                   /* ... and what it added up to */
	uint64_t sums[8];               /* ios-sweet: big surfaces, rows y with y % 8 == i (see surface_changed) */
	bool sums_known;
	unsigned quiet, checks;         /* fix44: looks in a row that found no change; looks made (the rows' phase) */
	GLenum to, internal, format, type;
	uint32_t plane, seed;
	GLsizei width, height;
	bool private_target;            /* ios-sweet: a wide-colour surface drawn into a texture of ours only (see my_attachImage) */
	IOSurfaceRef shadow;            /* ios-sweet 0156: the frame scaled to the panel by the GPU, for the display to copy */
	GLuint shadow_texture;          /* ... that surface's memory as a texture */
	IOSurfaceRef shadow_other;      /* fix14: and the one before, drawn into next time (shadow_draw: two in turn) */
	GLuint shadow_other_texture;
};

struct eagl {
	void *table[SLOTS];             /* [0] is the context itself: what every entry gets as its first argument */
	id object;                      /* the EAGLContext */
	struct redwood_gl *gl;
	unsigned long api;
	struct image images[256];
	unsigned image_count;
	GLuint framebuffer;             /* the one bound */
	GLuint colour;                  /* ... and the texture that is its colour attachment (0: none, or no texture) */
	GLuint reader;                  /* a framebuffer of ours, to read a texture back */
	GLuint writer;                  /* ... and one to copy a frame into its surface with (blit_targets) */
	GLuint peek, peek_colour;       /* ... and one with a renderbuffer of ours, for the trace to read pixels from (peek_pixels()) */
	GLsizei peek_width, peek_height;
	GLuint program;                 /* the one in use, as CoreAnimation has it */
	GLuint plain, lookup;           /* programs of ours for when that is none (plain_draw_begin()) */
	GLint plain_matrix, plain_textured, lookup_matrix;
	GLuint vibrant, masking;        /* two more: what a colour matrix does to what is behind, and to the layer */
	int blended;                    /* blending is off for such a draw, to be put back after it */
	bool no_vibrant;                /* the first of the two could not be made */
	GLint vibrant_matrix, vibrant_colours, masking_matrix, masking_colours;
	GLbitfield unclear;             /* a glClear put off until the next draw (clear_now()), and what it was to be made with */
	GLint unclear_box[4];
	GLfloat unclear_colour[4];
	GLboolean unclear_boxed;
	struct group_texture *groups;   /* CoreAnimation's textures: which are groups with a vibrant layer in them (group_draw_begin()) */
	GLuint group_cover, group_over, group_flat;     /* ... and our programs for them */
	bool group_failed;
	GLint group_cover_matrix, group_cover_texmat, group_over_matrix, group_over_texmat, group_over_colours;
	GLint group_flat_matrix, group_flat_colour;
	GLboolean group_blend;          /* the blending a draw of those had, to be put back after it */
	GLint group_blend_func[4];
	GLuint box;                     /* and one that makes a picture eight times smaller */
	GLint box_matrix, box_places;
	GLuint blur4;                   /* and for the four samples of a shadow's blur (blur4_fragment) */
	GLint blur4_matrix, blur4_places;
	GLuint halve, vblur;            /* and two for the blur whose radius varies (vblur_level(), vblur_draw_begin()) */
	GLuint span_mask_program;       /* fix39: ours, that copies a mask of CoreAnimation's spans (span_mask()) */
	GLint span_mask_box;
	GLuint span_mask_textures[16];
	unsigned span_mask_next;
	GLint halve_texel, vblur_matrix, vblur_radius, vblur_levels, vblur_normalize, vblur_paint;
	struct vblur_chain {
		GLuint picture;         /* CoreAnimation's texture, the first level (0: unused) */
		GLsizei width, height;
		GLuint level[VBLUR_LEVELS], framebuffer[VBLUR_LEVELS];  /* ours, from the second on (index 1 up) */
		GLsizei level_width[VBLUR_LEVELS], level_height[VBLUR_LEVELS];
		int made;               /* how many levels are made of the present picture, the first included */
		unsigned used;          /* the frame it was last used in */
	} chains[VBLUR_CHAINS];
	bool vblur_bound;               /* a draw of ours has textures of its own on units 2 to 5 */
	unsigned unit;                  /* the texture unit being spoken of */
	GLuint bound[8];                /* the 2D texture bound to each of the first units */
	const GLfloat *matrix;          /* where CoreAnimation keeps the matrix it gives its programs */
	struct {
		const void *pointer;
		GLsizei stride;
		GLint size;
		GLenum type;
	} arrays[8];                    /* the vertex arrays, as given */
	bool in_frame;
	struct {                        /* what the line a frame gets with glframes=1 says (frame_end()) */
		bool taken, boxed;      /* the first draw or clear into the display's picture seen; scissored */
		GLint box[4];
		uint32_t surface;       /* that picture's IOSurface */
		unsigned vrd, vrb, into_display;
		unsigned solid_spans, blended_spans;    /* line draws into it with blending off and on (glyphs' spans) */
		unsigned solid_ends, blended_ends;      /* ... and their lines' ends */
		unsigned other_spans, other_ends;       /* line draws into other targets */
	} line;
	/* a frame's worth */
	unsigned calls, draws, triangles, uploads, clears, last_draws;
	uint64_t upload_bytes, began, attaching, flushing;
	/* everything so far */
	unsigned frames, shaders, programs, errors, shared, refused;
	uint64_t all_calls, all_draws, all_triangles, readback_us, wait_us, attach_us, flush_us, frame_us;
	unsigned most_calls, most_triangles;
	const char *sources[256];       /* the text of the shaders being made, by name (modulo this) */
	bool fragment[256];             /* ... and which of the two kinds each is */
	unsigned plain_said;
};

static unsigned trace_first, trace_last;        /* the frames whose calls are written down */
static uint64_t trace_at;                       /* ... or the first frame from this time on (now_us()) */
static unsigned trace_draws;                    /* ... or the first frame after one of so many draws */
static unsigned trace_frames = 1, trace_left;   /* ... and how many frames from there on */
static int trace_lit;                           /* boot-arg gltrace_lit=1: count the lit pixels after every traced draw (slow) */
static int trace_function = -1, trace_function_after = 1;       /* boot-arg gltrace_function=N[,K]: the frames after the Kth draw ... */
static int trace_function_met;                                  /* ... CoreAnimation makes of its function N with no program */
static float trace_place[4];                    /* boot-arg gltrace_place=X0,Y0,X1,Y1: of those frames, only the draws that touch this */
static int trace_placed, trace_placing;         /* ... is set; ... and this frame is one of them */
static int trace_look;                          /* boot-arg gltrace_look=1: ... and what each of them left in the middle of itself */
static int trace_shaders;                       /* boot-arg gltrace_shaders=1: the text of the shaders of every program that draws */
static int trace_uniforms_on;                   /* boot-arg gltrace_uniforms=1: and what every traced draw gave its program */
static GLsizei trace_corners = 12;              /* boot-arg gltrace_corners=N: how many corners of a traced draw to write down */
static float trace_middle[2];                   /* ... which is here, as CoreAnimation counts */
static int trace_listed;                        /* the draw at hand is one of them */
static int all_shaders;                         /* boot-arg glshaders=1: the text of every shader, not of the first two */
static struct group_texture *group_of(struct eagl *e, GLuint texture);
static __thread struct eagl *current;
static struct eagl *contexts[8];
static uint32_t slot_calls[SLOTS];
static uint32_t slot_submits[SLOTS], slot_waits[SLOTS];  /* fix46 */
static uint64_t slot_wait_us[SLOTS];
static int check_errors = 1;            /* ask the library for an error after every call (the first frames) */
static int share_surfaces = 1;          /* boot-arg glcopy=1: 0 */
/*
 * A frame is not drawn into its surface's memory but into a texture of the library's own, and the
 * GPU copies it into the surface at the frame's end (one blit; the display's driver waits for that
 * submission, as it waited for the frame's last draw). Drawn into the surface's memory directly,
 * frames came out with parts of them missing, every other frame for a while -- Control Center's
 * modules, the home screen's icons -- where CoreAnimation reads the picture it is drawing to draw
 * over it (EXT_shader_framebuffer_fetch, the colour matrix over what is behind: our vibrant program);
 * a texture of the library's own does not show that, as a copy by the processor did not (glcopy=1).
 * Boot-arg glblit=0: the surface's memory, as before.
 */
static int blit_targets = 1;
static int all_sums;                     /* ios-sweet: glsums=1, every byte of a copied surface every frame */
static int wide_targets = 1;            /* ios-sweet: 'b3a8'/'w30r' targets drawn into textures of ours (glwide=0: refused) */
/*
 * A frame that is handed to the display must have been drawn. The display's driver waits for
 * the GPU itself before it puts a surface on the panel, on a thread of its own, and says so in
 * the registry ("RedwoodWaitsForGPU"); the window server is then at its next frame meanwhile.
 * With a driver that does not, the frame is waited for here (glFinish). Boot-arg glwait=1:
 * here in any case; glwait=0: nowhere, to see what the waiting costs (and frames half drawn).
 */
static int wait_for_frames = 1;
static int sync_frames = 1;             /* boot-arg glsync=0 (a test): a frame's end does not push what Mesa holds back (frame_end()) */
/*
 * EXT_shader_framebuffer_fetch -- a fragment shader reads the pixel it is about to write -- is
 * what CoreAnimation draws a number of things with where the library offers it: the shadows
 * under the home screen's labels, when they are of the kind that darkens only what is light,
 * are quads that read the picture and write it back, and a colour matrix over what is there
 * (the Search field's text) is one draw instead of a copy and a draw. Without the extension
 * CoreAnimation does the same with what OpenGL ES always has, at four times the submissions
 * for a home screen. (Mesa's driver for this GPU drew the first triangle of each such quad
 * with pixels of another tile, fragments of other icons under the labels, until it was given a
 * flush before the first draw that reads the picture after one that does not:
 * tools/mesa/freedreno-darwin.patch, fd6_draw.cc.) Boot-arg glfetch=0 keeps the extension from
 * CoreAnimation, to see the difference.
 */
static int fetch_offered = 1;

#define GL_SCISSOR_TEST                 0x0c11
#define GL_SCISSOR_BOX                  0x0c10
#define GL_COLOR_CLEAR_VALUE            0x0c22

static const char *eagl_slot_name(unsigned offset);
static void census_report(void);
static void clear_now(struct eagl *e);

/* ios-sweet (round z): the last calls, for the crash recorder below */
static volatile unsigned recent_calls[32], recent_at, in_call;

static void
eagl_enter(struct eagl *e, unsigned offset)
{
	recent_calls[recent_at++ % 32] = offset;
	in_call = offset;
	if (current != e) {
		if (!redwood_gl_make_current(e->gl)) {
			say("redwood-gl: the context cannot be made this thread's\n");
		}
		current = e;
	}
	slot_calls[offset / 8]++;
	e->calls++;
	if (slow_calls_us != 0) {
		call_began_us = now_us();
	}
	if (cause_on && !cause_tried) {
		cause_tried = 1;
		/* once, from the first call (the library and its shim are loaded by now) */
		cause_waits = (void (*)(unsigned long long *))dlsym(RTLD_DEFAULT, "sweet_drm_waits");
		if (cause_waits != NULL) {
			cause_submits = (unsigned long long (*)(void))dlsym(RTLD_DEFAULT, "sweet_drm_submits");
		}
		say("redwood-gl: fix46: GL calls' submits and waits %s\n", cause_submits != NULL ? "counted" :
		    "not counted (the shim has no sweet_drm_waits)");
	}
	if (cause_on && cause_submits != NULL) {
		cause_submits0 = cause_submits();
		cause_waits(cause_waits0);
	}
}

static void
eagl_leave(struct eagl *e, unsigned offset)
{
	GLenum error;

	in_call = 0;
	if (cause_on && cause_submits != NULL) {
		unsigned long long waits[3];

		cause_waits(waits);
		slot_submits[offset / 8] += (uint32_t)(cause_submits() - cause_submits0);
		slot_waits[offset / 8] += (uint32_t)(waits[0] + waits[1] - cause_waits0[0] - cause_waits0[1]);
		slot_wait_us[offset / 8] += waits[2] - cause_waits0[2];
	}
	if (check_errors && offset != 0x338 && (error = glGetError()) != 0) {
		if (e->errors++ < 60) {
			say("redwood-gl: %s: error %#x\n", eagl_slot_name(offset), error);
		}
	}
	if (slow_calls_us != 0) {
		uint64_t now = now_us();

		/* "tl: slow NAME US at US, frame N": a call that took long, and when it ended (tools/frames.py) */
		if (now - call_began_us >= slow_calls_us) {
			say("tl: slow %s %llu at %llu, frame %u%s\n", eagl_slot_name(offset), now - call_began_us, now, e->frames + 1,
			    e->in_frame ? "" : " (before its first draw)");
		}
	}
}

/* fix46: the GL call in progress, for the shim's jc lines (looked up with dlsym) */
__attribute__((visibility("default"))) const char *sweet_gl_call_name(void);
__attribute__((visibility("default"))) const char *
sweet_gl_call_name(void)
{
	const char *phase = cause_phase;
	unsigned offset = in_call;

	if (phase != NULL) {
		return phase;
	}
	return offset != 0 ? eagl_slot_name(offset) : "between-calls";
}

/* An entry the library has no function for: say so, once an entry. */
static long
eagl_missing(void *context, unsigned offset)
{
	struct eagl *e = context;

	eagl_enter(e, offset);
	if (slot_calls[offset / 8] == 1) {
		say("redwood-gl: CALLED AND NOT THERE: entry %#x, %s\n", offset, eagl_slot_name(offset));
	}
	return 0;
}

static struct eagl *
context_of(id object)
{
	for (unsigned i = 0; i < sizeof(contexts) / sizeof(contexts[0]); i++) {
		if (contexts[i] != NULL && contexts[i]->object == object) {
			return contexts[i];
		}
	}
	return NULL;
}

/* ---- what CoreAnimation asks for: kept for the summary ------------------------------------------- */

struct format_use {
	GLenum internal, format, type;
	unsigned count, widest, tallest;
	const char *how;
};
static struct format_use formats[48];
static unsigned widest_texture, tallest_texture;

static void
note_format(const char *how, GLenum internal, GLenum format, GLenum type, GLsizei width, GLsizei height)
{
	struct format_use *use = NULL;

	for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
		if (formats[i].count == 0 || (formats[i].how == how && formats[i].internal == internal &&
		    formats[i].format == format && formats[i].type == type)) {
			use = &formats[i];
			break;
		}
	}
	if ((unsigned)width > widest_texture) {
		widest_texture = (unsigned)width;
	}
	if ((unsigned)height > tallest_texture) {
		tallest_texture = (unsigned)height;
	}
	if (use == NULL) {
		return;
	}
	if (use->count++ == 0) {
		use->how = how;
		use->internal = internal;
		use->format = format;
		use->type = type;
		say("redwood-gl: a new kind of texture: %s, internal format %#x, format %#x, type %#x, %d x %d\n", how, internal,
		    format, type, width, height);
	}
	if ((unsigned)width > use->widest) {
		use->widest = (unsigned)width;
	}
	if ((unsigned)height > use->tallest) {
		use->tallest = (unsigned)height;
	}
}

static void
summary(struct eagl *e)
{
	unsigned frames = e->frames ? e->frames : 1;

	say("redwood-gl: after %u frames: %llu calls, %llu draws and %llu triangles a frame on average; the most in one: "
	    "%u calls, %u triangles; %llu us a frame, of which %llu handing the commands on, %llu waiting for the picture "
	    "to be drawn and %llu copying it out, and before each %llu making textures of IOSurfaces; %u IOSurfaces were "
	    "the textures' memory, %u had to be copied; %u shaders, %u programs; biggest texture %u x %u; %u errors\n",
	    e->frames, e->all_calls / frames, e->all_draws / frames, e->all_triangles / frames, e->most_calls,
	    e->most_triangles, e->frame_us / frames, e->flush_us / frames, e->wait_us / frames, e->readback_us / frames,
	    e->attach_us / frames, e->shared, e->refused, e->shaders, e->programs, widest_texture, tallest_texture, e->errors);
	for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]) && formats[i].count; i++) {
		say("redwood-gl:   textures: %s %#x/%#x/%#x: %u times, up to %u x %u\n", formats[i].how, formats[i].internal,
		    formats[i].format, formats[i].type, formats[i].count, formats[i].widest, formats[i].tallest);
	}
	for (unsigned offset = 8; offset < SLOTS * 8; offset += 8) {
		if (slot_calls[offset / 8] && cause_on && (slot_submits[offset / 8] || slot_waits[offset / 8])) {
			say("redwood-gl:   %-28s %u (fix46: %u submits, %u waits, %llu us waiting)\n", eagl_slot_name(offset),
			    slot_calls[offset / 8], slot_submits[offset / 8], slot_waits[offset / 8],
			    (unsigned long long)slot_wait_us[offset / 8]);
		} else if (slot_calls[offset / 8]) {
			say("redwood-gl:   %-28s %u\n", eagl_slot_name(offset), slot_calls[offset / 8]);
		}
	}
	if (cause_on && cause_submits != NULL) {
		unsigned long long waits[3], submits = cause_submits(), in_calls = 0, waited = 0;

		cause_waits(waits);
		for (unsigned i = 0; i < SLOTS; i++) {
			in_calls += slot_submits[i];
			waited += slot_waits[i];
		}
		say("redwood-gl:   fix46: in all %llu submits and %llu waits (%llu us), of them outside GL calls %llu submits, "
		    "%llu waits\n", submits, waits[0] + waits[1], waits[2], submits - in_calls, waits[0] + waits[1] - waited);
	}
}

/* ---- IOSurfaces ----------------------------------------------------------------------------------- */

static struct image *
image_of(struct eagl *e, GLuint texture)
{
	for (unsigned i = 0; i < e->image_count; i++) {
		if (e->images[i].texture == texture) {
			return &e->images[i];
		}
	}
	return NULL;
}

static void shadow_drop(struct image *image);

static struct image *
image_new(struct eagl *e, GLuint texture, IOSurfaceRef surface)
{
	struct image *image = image_of(e, texture);

	if (image == NULL) {
		if (e->image_count == sizeof(e->images) / sizeof(e->images[0])) {
			say("redwood-gl: more textures with IOSurfaces than there is room for\n");
			return NULL;
		}
		image = &e->images[e->image_count++];
	} else {
		if (image->mirror != 0) {
			glDeleteTextures(1, &image->mirror);
		}
		shadow_drop(image);
		CFRelease(image->surface);
	}
	memset(image, 0, sizeof(*image));
	image->texture = texture;
	image->surface = (IOSurfaceRef)CFRetain(surface);
	return image;
}

static void
image_forget(struct eagl *e, GLuint texture)
{
	struct image *image = image_of(e, texture);

	if (image != NULL) {
		if (image->mirror != 0) {
			glDeleteTextures(1, &image->mirror);
		}
		shadow_drop(image);
		CFRelease(image->surface);
		*image = e->images[--e->image_count];
	}
}

/* Apple's OpenGL ES takes blue-first pixels into a texture called GL_RGBA; everybody else's calls the texture so too. */
static GLenum
internal_format(GLenum internal, GLenum format)
{
	return format == GL_BGRA && internal == GL_RGBA ? GL_BGRA : internal;
}

static unsigned
bytes_a_pixel(GLenum format, GLenum type)
{
	unsigned parts = format == GL_RGBA || format == GL_BGRA ? 4 : format == 0x1907 ? 3 :        /* RGB */
	    format == 0x8227 || format == 0x190a ? 2 : 1;                                           /* RG, luminance + alpha */

	switch (type) {
	case GL_UNSIGNED_BYTE:
		return parts;
	case 0x140b: case 0x8d61: case 0x1403:          /* half floats, 16 bits */
		return 2 * parts;
	case 0x1406:                                    /* floats */
		return 4 * parts;
	case 0x8368:                                    /* 2:10:10:10 in a word */
		return 4;
	default:
		return 2;                               /* the packed 16-bit kinds */
	}
}

/*
 * For a surface drawn into (blit_targets): a second texture that is the surface's memory, for the
 * frame to be copied into by the GPU; the texture CoreAnimation draws into stays the library's own.
 * The texture that is bound is bound again after.
 */
static bool
surface_mirrored(struct eagl *e, struct image *image)
{
	IOSurfaceRef surface = image->surface;
	GLint bound = 0;

	if (!blit_targets || !share_surfaces || !image->target || image->alpha_first ||
	    image->format != GL_BGRA || image->type != GL_UNSIGNED_BYTE || image->plane != 0 ||
	    (size_t)image->width != IOSurfaceGetWidth(surface) || (size_t)image->height != IOSurfaceGetHeight(surface)) {
		return false;
	}
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
	glGenTextures(1, &image->mirror);
	glBindTexture(GL_TEXTURE_2D, image->mirror);
	if (!redwood_gl_surface_texture(e->gl, IOSurfaceGetID(surface))) {
		glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
		glDeleteTextures(1, &image->mirror);
		image->mirror = 0;
		return false;
	}
	glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
	e->shared++;
	return true;
}

/*
 * Make a texture, which is bound, of its IOSurface's own memory, if that is what is asked for
 * (the whole of a surface of blue-first pixels, the same way up) and the library can do it.
 */
static bool
surface_shared(struct eagl *e, struct image *image)
{
	IOSurfaceRef surface = image->surface;

	if (!share_surfaces || image->invert || image->alpha_first || image->format != GL_BGRA || image->type != GL_UNSIGNED_BYTE ||
	    image->plane != 0 || (size_t)image->width != IOSurfaceGetWidth(surface) ||
	    (size_t)image->height != IOSurfaceGetHeight(surface) ||
	    !redwood_gl_surface_texture(e->gl, IOSurfaceGetID(surface))) {
		e->refused++;
		return false;
	}
	image->shared = true;
	e->shared++;
	return true;
}

/*
 * A surface that is shown goes on being drawn into after the texture has been made of it -- a
 * sign an application draws for one of its layers, a picture CoreAnimation has made a surface
 * around -- and not everybody who draws says so: often no seed moves, and the texture is not
 * made again. A GPU that has the memory itself shows what is there. A copy has to notice: once
 * a frame, when the texture is about to be drawn with, the memory is added up, and copied again
 * if the sum has changed.
 */
/*
 * ios-sweet (2026-11-26), after the Galaxy S7 port (wardevsa/ios-a5xelte, herolte branch, "0334": 12.5% -> 0.9%):
 * adding up every byte of every copied surface each frame was 11% of backboardd's samples in round aj. A surface of
 * more than 256 KB has one eighth of its rows looked at a frame (rows y with y % 8 == the frame's phase), against what
 * those rows added up to before; when that eighth has changed, all eight are added up again (it is about to be copied
 * anyway). A change in a big surface is seen within eight frames; small ones are still looked at whole, every frame.
 * glsums=1 in /var/sweet/glargs: every byte every frame, as before.
 */
/*
 * fix42: the same sums, four at a time. fix41's kernel profile put surface_changed at ~8 % of backboardd's CPU on the
 * widgets page (49 copied surfaces a frame, two of them wallpapers of 5 and 9 MB, an eighth of their rows a frame): one
 * multiply waited for the one before, 8 bytes at a time. Four lanes that do not wait for each other, folded at the
 * end; what is looked at, and when, is as before (a change is seen as before, the sums are only other numbers).
 */
static inline uint64_t
sum_mix(uint64_t sum, uint64_t word)
{
	sum = (sum ^ word) * 0x9e3779b97f4a7c15ull;
	return sum ^ (sum >> 29);
}

static uint64_t
bytes_sum(const uint8_t *at, size_t length, uint64_t seed)
{
	uint64_t s0 = seed, s1 = seed ^ 0x243f6a8885a308d3ull, s2 = seed ^ 0x13198a2e03707344ull, s3 = seed ^ 0xa4093822299f31d0ull;
	uint64_t w0, w1, w2, w3;
	size_t i = 0;

	for (; i + 32 <= length; i += 32) {
		memcpy(&w0, at + i, 8);
		memcpy(&w1, at + i + 8, 8);
		memcpy(&w2, at + i + 16, 8);
		memcpy(&w3, at + i + 24, 8);
		s0 = sum_mix(s0, w0);
		s1 = sum_mix(s1, w1);
		s2 = sum_mix(s2, w2);
		s3 = sum_mix(s3, w3);
	}
	for (; i + 8 <= length; i += 8) {
		memcpy(&w0, at + i, 8);
		s0 = sum_mix(s0, w0);
	}
	return sum_mix(sum_mix(sum_mix(s0, s1), s2), s3);
}

static uint64_t
rows_sum(const uint8_t *base, size_t row, size_t used, GLsizei height, unsigned phase)
{
	uint64_t sum = used ^ phase;

	for (GLsizei y = (GLsizei)phase; y < height; y += 8) {
		sum = bytes_sum(base + row * (size_t)y, used, sum);
	}
	return sum;
}

static bool
surface_changed(struct eagl *e, struct image *image)
{
	IOSurfaceRef surface = image->surface;
	size_t row = IOSurfaceGetBytesPerRow(surface);
	size_t size = row * (size_t)(image->height - 1) + (size_t)image->width * bytes_a_pixel(image->format, image->type);
	size_t used = (size_t)image->width * bytes_a_pixel(image->format, image->type);
	const uint8_t *base = IOSurfaceGetBaseAddress(surface);
	uint64_t sum = size;

	if (image->looked == e->frames + 1 || base == NULL || IOSurfaceGetPlaneCount(surface) > 0 || image->height <= 0) {
		return false;
	}
	/*
	 * fix44: a surface that has not changed for a while is looked at every fourth frame. fix43's profile (the
	 * display thread, named): surface_changed's sums were still ~9 % of its running time on the widgets page -- the
	 * wallpapers of 5 and 9 MB and ~50 small surfaces, unchanged frame after frame. After 64 looks without a change
	 * (~1 s), every fourth frame only; any change, and it is every frame again. Big surfaces keep their eighth of the
	 * rows a look, the phase turning with the looks, so every row is still looked at (within 32 frames for a quiet one,
	 * 8 for a busy one); a seed that moves is seen at once, as before (the caller). all_sums: as before.
	 */
	if (!all_sums && image->quiet >= 64 && (e->frames & 3) != 0) {
		return false;
	}
	image->looked = e->frames + 1;
	if (!all_sums && size > (256u << 10)) {
		unsigned phase = image->checks++ % 8;

		if (used > row) {
			used = row;
		}
		if (image->sums_known && rows_sum(base, row, used, image->height, phase) == image->sums[phase]) {
			image->quiet += image->quiet < 64;
			return false;
		}
		for (unsigned i = 0; i < 8; i++) {
			image->sums[i] = rows_sum(base, row, used, image->height, i);
		}
		image->sums_known = true;
		image->quiet = 0;
		return true;
	}
	sum = bytes_sum(base, size, sum);       /* fix42 */
	if (sum == image->sum) {
		image->quiet += image->quiet < 64;
		return false;
	}
	image->sum = sum;
	image->quiet = 0;
	return true;
}

/* Fill a texture, which is bound, from its IOSurface, unless it is the surface. */
static void
surface_to_texture(struct eagl *e, struct image *image)
{
	IOSurfaceRef surface = image->surface;
	bool planar = IOSurfaceGetPlaneCount(surface) > 0;
	size_t row = planar ? IOSurfaceGetBytesPerRowOfPlane(surface, image->plane) : IOSurfaceGetBytesPerRow(surface);
	unsigned pixel = bytes_a_pixel(image->format, image->type);
	GLint row_length = 0, alignment = 4;
	uint8_t *base, *flipped = NULL;
	bool alpha_first = image->alpha_first && !planar && pixel == 4;

	if (image->shared) {
		return;
	}
	if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) != 0) {
		say("redwood-gl: an IOSurface cannot be locked\n");
		return;
	}
	base = planar ? IOSurfaceGetBaseAddressOfPlane(surface, image->plane) : IOSurfaceGetBaseAddress(surface);
	if ((image->invert || alpha_first) && (flipped = calloc(row, (size_t)image->height)) != NULL) {
		for (GLsizei y = 0; y < image->height; y++) {
			const uint8_t *from = base + row * (size_t)(image->invert ? image->height - 1 - y : y);
			uint8_t *to = flipped + row * (size_t)y;
			size_t used = (size_t)image->width * pixel;     /* (the last row may end where its pixels do) */

			if (!alpha_first) {
				memcpy(to, from, used < row ? used : row);
				continue;
			}
			/* opacity, blue, green, red in memory: into the order OpenGL ES was told */
			for (size_t at = 0; at + 4 <= used && at + 4 <= row; at += 4) {
				to[at] = from[at + (image->format == GL_BGRA ? 1 : 3)];
				to[at + 1] = from[at + 2];
				to[at + 2] = from[at + (image->format == GL_BGRA ? 3 : 1)];
				to[at + 3] = from[at];
			}
		}
		base = flipped;
	}
	glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)(row / pixel));
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(image->to, 0, (GLint)internal_format(image->internal, image->format), image->width, image->height, 0,
	    image->format, image->type, base);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
	glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
	if (trace_placing) {
		size_t set[4] = { 0, 0, 0, 0 }, size = row * (size_t)(image->height - 1) + (size_t)image->width * pixel;

		for (size_t at = 0; at < size; at++) {
			set[at & 3] += base[at] != 0;
		}
		say("gl-at: frame %u: texture %u filled from surface %u (pixel format %#x, %d x %d, %zu bytes a row, %zu a pixel by the "
		    "surface, %u by the texture: internal format %#x, format %#x, type %#x): of %zu bytes as they go to the texture, "
		    "not zero: %zu %zu %zu %zu (first, second, third, fourth of every four)\n", e->frames + 1, image->texture,
		    IOSurfaceGetID(surface),
		    (unsigned)IOSurfaceGetPixelFormat(surface), image->width, image->height, row,
		    IOSurfaceGetBytesPerElement(surface), pixel, image->internal, image->format, image->type, size, set[0], set[1],
		    set[2], set[3]);
		if (image->height == 1 && pixel == 2 && image->width >= 16) {
			char entries[200] = "";
			size_t used = 0;

			for (int i = 0; i < 16; i++) {
				size_t at = (size_t)(i * (image->width - 1) / 15) * 2;

				used += (size_t)snprintf(entries + used, sizeof(entries) - used, " %u/%u", base[at], base[at + 1]);
			}
			say("gl-at:     a table; sixteen of its entries, first to last:%s\n", entries);
		}
	}
	IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL);
	free(flipped);
	image->seed = IOSurfaceGetSeed(surface);
	e->uploads++;
	e->upload_bytes += row * (size_t)image->height;
}

/* What has been drawn into a texture, into its IOSurface, unless it is there (frame_end() waits for it). */
/*
 * ios-sweet, kernel patch 0156: the display scaled every 828x1792 frame down to the 720x1604 panel on the CPU, 13.6 ms
 * a frame, where a one-to-one copy takes ~1 ms. So a frame of a surface the display shows is drawn once more here,
 * scaled by the GPU with a linear filter, into a panel-sized surface of ours (its shadow), and the kernel is told
 * (sysctl sweetmali.fbshadow), after which it copies the shadow one to one. The kernel says which surfaces the
 * display has been swapping and the sizes; /var/sweet/gl-noshadow or boot-arg sweetfbshadow=0 turns this off.
 */
static uint32_t shadow_info[8];         /* panel w, h, presented w, h, surfaces swapped (the kernel's) */
static int shadow_on = -1;
static unsigned shadows_made;

static void
shadow_drop(struct image *image)
{
	if (image->shadow != NULL) {
		uint32_t pair[2] = { IOSurfaceGetID(image->surface), 0 };

		(void)sysctlbyname("sweetmali.fbshadow", NULL, NULL, pair, sizeof(pair));
		if (image->shadow_texture != 0) {
			glDeleteTextures(1, &image->shadow_texture);
		}
		CFRelease(image->shadow);
		image->shadow = NULL;
		image->shadow_texture = 0;
	}
	if (image->shadow_other != NULL) {
		if (image->shadow_other_texture != 0) {
			glDeleteTextures(1, &image->shadow_other_texture);
		}
		CFRelease(image->shadow_other);
		image->shadow_other = NULL;
		image->shadow_other_texture = 0;
	}
}

static void
shadow_look(void)
{
	size_t size = sizeof(shadow_info);

	if (shadow_on < 0) {
		shadow_on = access("/var/sweet/gl-noshadow", F_OK) != 0;
	}
	if (!shadow_on || sysctlbyname("sweetmali.fbshadow", shadow_info, &size, NULL, 0) != 0 || size < sizeof(shadow_info)) {
		shadow_info[0] = 0;
	}
}

static IOSurfaceRef
shadow_surface(uint32_t width, uint32_t height)
{
	int32_t w = (int32_t)width, h = (int32_t)height, bpe = 4, row = (int32_t)width * 4, format = 0x42475241; /* 'BGRA' */
	const void *keys[] = { kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement, kIOSurfaceBytesPerRow,
		kIOSurfacePixelFormat };
	const void *values[5];
	CFDictionaryRef properties;
	IOSurfaceRef surface;

	values[0] = CFNumberCreate(NULL, kCFNumberSInt32Type, &w);
	values[1] = CFNumberCreate(NULL, kCFNumberSInt32Type, &h);
	values[2] = CFNumberCreate(NULL, kCFNumberSInt32Type, &bpe);
	values[3] = CFNumberCreate(NULL, kCFNumberSInt32Type, &row);
	values[4] = CFNumberCreate(NULL, kCFNumberSInt32Type, &format);
	properties = CFDictionaryCreate(NULL, keys, values, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	for (int i = 0; i < 5; i++) {
		CFRelease(values[i]);
	}
	surface = IOSurfaceCreate(properties);
	CFRelease(properties);
	return surface;
}

static void
shadow_draw(struct eagl *e, struct image *image)
{
	uint32_t id = IOSurfaceGetID(image->surface), pw = shadow_info[0], ph = shadow_info[1];
	bool swapped = false;
	GLint read = 0, draw = 0, bound = 0;

	if (pw == 0 || (uint32_t)image->width != shadow_info[2] || (uint32_t)image->height != shadow_info[3]) {
		return;
	}
	for (int i = 4; i < 8; i++) {
		swapped |= shadow_info[i] == id;
	}
	/*
	 * 2026-11-27 (fix12): a surface that has a shadow has it named to the kernel, which copies that shadow to the panel
	 * at every swap of the surface. If the surface had fallen out of the kernel's list of the last four swapped (it
	 * keeps four, one in, one out) its shadow was not drawn again, and the panel was given an older frame -- seen in
	 * fix11's pictures: the display's picture and its shadow, taken one after the other, showed the widgets in two
	 * different places. So a surface with a shadow has it drawn every time; the list only decides who gets one.
	 */
	if (!swapped && image->shadow == NULL) {
		return;
	}
	if (!swapped) {
		static unsigned unlisted;

		if (unlisted++ < 8) {
			say("redwood-gl: surface %u is not among the last four swapped (%u %u %u %u): its shadow drawn anyway\n", id,
			    shadow_info[4], shadow_info[5], shadow_info[6], shadow_info[7]);
		}
	}
	/*
	 * fix14: two shadows a surface, drawn into in turn. With one, the GPU drew a surface's next frame into the shadow
	 * the kernel could still be copying to the panel (0169 has the copy wait for the scan, up to 11 ms, and the
	 * display has only two surfaces): the panel got rows of two frames. The kernel copies the one named last.
	 */
	if (image->shadow != NULL && image->shadow_texture != 0) {
		IOSurfaceRef s = image->shadow;
		GLuint t = image->shadow_texture;

		image->shadow = image->shadow_other;
		image->shadow_texture = image->shadow_other_texture;
		image->shadow_other = s;
		image->shadow_other_texture = t;
	}
	if (image->shadow == NULL) {
		image->shadow = shadow_surface(pw, ph);
		if (image->shadow == NULL) {
			return;
		}
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
		glGenTextures(1, &image->shadow_texture);
		glBindTexture(GL_TEXTURE_2D, image->shadow_texture);
		if (!redwood_gl_surface_texture(e->gl, IOSurfaceGetID(image->shadow))) {
			glDeleteTextures(1, &image->shadow_texture);
			image->shadow_texture = 0;
		}
		glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
		if (shadows_made++ < 8) {
			say("redwood-gl: surface %u (%d x %d) gets a panel-sized shadow, surface %u (%u x %u)%s\n", id, image->width,
			    image->height, IOSurfaceGetID(image->shadow), pw, ph, image->shadow_texture != 0 ? "" : ": NOT a texture");
		}
	}
	if (image->shadow_texture == 0) {
		return;
	}
	if (e->reader == 0) {
		glGenFramebuffers(1, &e->reader);
	}
	if (e->writer == 0) {
		glGenFramebuffers(1, &e->writer);
	}
	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, e->reader);
	glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->texture, 0);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->writer);
	glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->shadow_texture, 0);
	glBlitFramebuffer(0, 0, image->width, image->height, 0, image->invert ? (GLint)ph : 0, (GLint)pw,
	    image->invert ? 0 : (GLint)ph, GL_COLOR_BUFFER_BIT, GL_LINEAR);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
	{
		uint32_t pair[2] = { id, IOSurfaceGetID(image->shadow) };
		(void)sysctlbyname("sweetmali.fbshadow", NULL, NULL, pair, sizeof(pair));
	}
}

static void
target_to_surface(struct eagl *e, struct image *image)
{
	IOSurfaceRef surface = image->surface;
	size_t row = IOSurfaceGetBytesPerRow(surface);
	uint8_t *base;

	image->drawn = false;
	if (image->private_target) {
		return;                 /* ios-sweet: what is drawn stays in the texture (wide-colour surfaces) */
	}
	if (image->mirror != 0) {
		GLint read = 0, draw = 0;

		/* the frame into the surface's memory, by the GPU (blit_targets); upside down if it is drawn so */
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
		if (e->reader == 0) {
			glGenFramebuffers(1, &e->reader);
		}
		if (e->writer == 0) {
			glGenFramebuffers(1, &e->writer);
		}
		glBindFramebuffer(GL_READ_FRAMEBUFFER, e->reader);
		glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->texture, 0);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->writer);
		glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->mirror, 0);
		glBlitFramebuffer(0, 0, image->width, image->height, 0, image->invert ? image->height : 0, image->width,
		    image->invert ? 0 : image->height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
		shadow_draw(e, image);  /* ios-sweet 0156 */
		if (IOSurfaceLock(surface, 0, NULL) == 0) {
			IOSurfaceUnlock(surface, 0, NULL);
		}
		return;
	}
	if (image->shared) {
		/* whoever looks at the surface's seed is to see that it has changed */
		if (IOSurfaceLock(surface, 0, NULL) == 0) {
			IOSurfaceUnlock(surface, 0, NULL);
		}
		shadow_draw(e, image);  /* ios-sweet 0156: drawn in place (glblit=0) has its shadow too */
		return;
	}
	if (e->reader == 0) {
		glGenFramebuffers(1, &e->reader);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, e->reader);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image->texture, 0);
	if (IOSurfaceLock(surface, 0, NULL) == 0) {
		base = IOSurfaceGetBaseAddress(surface);
		glPixelStorei(GL_PACK_ROW_LENGTH, (GLint)(row / 4));
		glPixelStorei(GL_PACK_ALIGNMENT, 4);
		if (!image->invert) {
			glReadPixels(0, 0, image->width, image->height, GL_BGRA, GL_UNSIGNED_BYTE, base);
		} else {
			for (GLsizei y = 0; y < image->height; y++) {
				glReadPixels(0, y, image->width, 1, GL_BGRA, GL_UNSIGNED_BYTE, base + row * (size_t)(image->height - 1 - y));
			}
		}
		glPixelStorei(GL_PACK_ROW_LENGTH, 0);
		IOSurfaceUnlock(surface, 0, NULL);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, e->framebuffer);
}

/*
 * For looking at what is drawn on the way to the picture (boot-arg glshow=TEXTURE): that texture's
 * pixels are put over the top left corner of the picture as it goes out. glshow=WxH takes, instead
 * of a name that is a new one every run, whichever texture is of that size; glshow_part=W,H only
 * that much of its corner and glshow_zoom=N every pixel of it as a square of N, for a texture
 * whose few pixels in a corner are what matters (a material's backdrop, say).
 */
#define GL_TEXTURE_WIDTH        0x1000
#define GL_TEXTURE_HEIGHT       0x1001

static GLuint shown_texture;
/*
 * Boot-arg glskip=N[,N...]: the draws of those programs are left out of the picture, which says
 * what in it is their work. A program's number is the same from run to run, because CoreAnimation
 * builds its programs in the same order every time (the trace prints it: "program 111").
 */
static GLuint skipped[8];
static unsigned skipping;

static bool
skip_draw(struct eagl *e)
{
	for (unsigned i = 0; i < skipping; i++) {
		if (skipped[i] == e->program) {
			static GLuint told[8];
			static unsigned telling;

			for (unsigned k = 0; k < telling; k++) {
				if (told[k] == e->program) {
					return true;
				}
			}
			if (telling < sizeof(told) / sizeof(told[0])) {
				told[telling++] = e->program;
			}
			say("redwood-gl: the draws of program %u are left out\n", e->program);
			return true;
		}
	}
	return false;
}

static GLint shown_wanted[2];                   /* boot-arg glshow=WxH: the size to look for instead */
static GLint shown_part[2];                     /* boot-arg glshow_part=W,H: that much of its corner */
static GLint shown_zoom = 1;                    /* boot-arg glshow_zoom=N */

static GLuint shown_told;                       /* (the one written down as being shown) */

/* What sizes the textures are, when the one asked for is not among them. */
static void
say_sizes(void)
{
	GLint bound = 0;
	char line[600] = "";
	size_t used = 0;

	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
	for (GLuint name = 1; name < 512 && used < sizeof(line) - 24; name++) {
		GLint width = 0, height = 0;

		if (!glIsTexture(name)) {
			continue;
		}
		glBindTexture(GL_TEXTURE_2D, name);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		used += (size_t)snprintf(line + used, sizeof(line) - used, " %u:%dx%d", name, width, height);
	}
	glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
	say("redwood-gl: glshow: the textures there are:%s\n", line);
}

/* glshow=WxH: the first texture of that size there is (names are handed out afresh every run). */
static GLuint
texture_of_size(GLint want_width, GLint want_height)
{
	GLint bound = 0;
	GLuint found = 0;

	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
	for (GLuint name = 1; name < 512 && found == 0; name++) {
		GLint width = 0, height = 0;

		if (!glIsTexture(name)) {
			continue;
		}
		glBindTexture(GL_TEXTURE_2D, name);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		/* within a few pixels: the size of a backdrop's texture is a pixel or two different every run */
		if (width - want_width <= 8 && want_width - width <= 8 && height - want_height <= 8 && want_height - height <= 8) {
			found = name;
		}
	}
	glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
	return found;
}

static void
show_texture(struct eagl *e, struct image *image)
{
	GLint width = 0, height = 0, bound = 0;
	size_t row = IOSurfaceGetBytesPerRow(image->surface);
	uint8_t *pixels, *base;
	GLuint texture = shown_texture;

	if (shown_wanted[0] > 0 && (texture = texture_of_size(shown_wanted[0], shown_wanted[1])) == 0) {
		static unsigned said;

		if (said++ == 0) {
			say("redwood-gl: glshow: there is no texture of %d x %d\n", shown_wanted[0], shown_wanted[1]);
			say_sizes();
		}
		return;
	}
	if (shown_told != texture) {
		shown_told = texture;
		say("redwood-gl: glshow: the texture %u, %d of it by %d, every pixel a square of %d\n", texture,
		    shown_part[0] > 0 ? shown_part[0] : -1, shown_part[1] > 0 ? shown_part[1] : -1, shown_zoom);
	}
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
	glBindTexture(GL_TEXTURE_2D, texture);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
	glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
	if (shown_part[0] > 0) {
		width = shown_part[0] < width ? shown_part[0] : width;
		height = shown_part[1] < height ? shown_part[1] : height;
	}
	if (width <= 0 || height <= 0 || (pixels = malloc((size_t)width * (size_t)height * 4)) == NULL) {
		return;
	}
	glBindFramebuffer(GL_FRAMEBUFFER, e->reader);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glBindFramebuffer(GL_FRAMEBUFFER, e->framebuffer);
	if (glGetError() == 0 && IOSurfaceLock(image->surface, 0, NULL) == 0) {
		base = IOSurfaceGetBaseAddress(image->surface);
		for (GLint y = 0; y < height * shown_zoom && y < image->height; y++) {
			const uint8_t *from = pixels + (size_t)(y / shown_zoom) * (size_t)width * 4;
			uint8_t *to = base + row * (size_t)y;

			for (GLint x = 0; x < width * shown_zoom && x < image->width; x++) {
				memcpy(to + 4 * (size_t)x, from + 4 * (size_t)(x / shown_zoom), 4);
			}
		}
		IOSurfaceUnlock(image->surface, 0, NULL);
	}
	free(pixels);
}

/* Before the first drawing of a frame: the textures whose IOSurfaces somebody has written to since. */
static void
frame_begin(struct eagl *e)
{
	GLint bound = 0;
	bool rebound = false;

	if (e->in_frame) {
		return;
	}
	e->in_frame = true;
	e->began = now_us();
	{
		/*
		 * fix16: the render thread on a big core (kernel 0170 binds a thread when it names itself). CoreAnimation can
		 * draw from a new thread later on (one profile of payload-an's boot had the display thread on the small cores
		 * again): a thread that draws a frame for the first time names itself again, with its own name, so the kernel
		 * sees it.
		 */
		static pthread_t last;
		pthread_t self = pthread_self();

		if (self != last) {
			char name[64] = "";

			last = self;
			if (pthread_getname_np(self, name, sizeof(name)) == 0 && name[0] != 0) {
				(void)pthread_setname_np(name);
			}
		}
	}
	eagl_tracing = e->frames + 1 >= trace_first && e->frames + 1 <= trace_last;
	if ((trace_at != 0 && e->began >= trace_at) || (trace_draws != 0 && e->last_draws >= trace_draws) || trace_function_met) {
		trace_left = trace_frames;      /* (once) */
		trace_at = 0;
		trace_draws = 0;
		trace_function_met = 0;
		trace_function = -1;
	}
	trace_placing = 0;
	if (trace_left != 0) {
		trace_left--;
		eagl_tracing = !trace_placed;
		trace_placing = trace_placed;
	} else if (eagl_tracing && trace_placed) {
		/* (gltrace=FIRST-LAST with gltrace_place: a line a draw for those frames too) */
		eagl_tracing = 0;
		trace_placing = 1;
	}
	if (eagl_tracing) {
		eagl_trace("---- frame %u (framebuffer %u)\n", e->frames + 1, e->framebuffer);
	}
	for (unsigned i = 0; i < e->image_count; i++) {
		struct image *image = &e->images[i];

		if (image->target || image->shared || IOSurfaceGetSeed(image->surface) == image->seed) {
			continue;
		}
		if (!rebound) {
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
			rebound = true;
		}
		glBindTexture(image->to, image->texture);
		surface_to_texture(e, image);
	}
	if (rebound) {
		glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
	}
}

/*
 * glFlush, glFinish: what was drawn must be where the display takes it from. `finished`: the
 * library has been waited for already.
 */
static void frame_functions(struct eagl *e);
static void (*sweet_frame_mark)(void);   /* ios-sweet: sweet_drm_frame_mark() of the GPU shim inside libOSMesa */
static void shots_at_frame_end(struct eagl *e);
static void chain_batch_end(struct eagl *e, const char *why);
static struct image *timed_shot_due(struct eagl *e);
static void timed_shot_take(struct eagl *e, struct image *display);
/*
 * fix33 (measurement): what the GPU can move, at the size the frames are drawn at -- "1.24 ms a chain" means nothing
 * without a ceiling to read it against. glbench=N: N copies of a full surface (a write and a read each, the way a
 * chain's writeback and preload do), then N clears, at the largest framebuffer seen (828x1792 until one is). Once,
 * three frames in: the GPU is waited for there and then, and it says so.
 */
static unsigned bench_times;
static bool bench_done;

static void
gpu_benchmark(struct eagl *e)
{
	GLuint textures[2] = { 0, 0 }, framebuffers[2] = { 0, 0 };
	GLint w = 828, h = 1792, was = 0, viewport[4] = { 0, 0, 0, 0 }, box[4] = { 0, 0, 0, 0 }, texture = 0;
	GLboolean boxed;
	uint64_t began, took;
	unsigned long long bytes;
	unsigned i;

	if (bench_done || bench_times == 0 || e->frames < 3) {
		return;
	}
	bench_done = true;
	for (i = 0; i < e->image_count; i++) {
		if (e->images[i].target && e->images[i].width >= 1000 && e->images[i].height >= 2000) {
			w = (GLint)e->images[i].width;
			h = (GLint)e->images[i].height;
			break;
		}
	}
	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &was);
	glGetIntegerv(0x0BA2, viewport);
	boxed = glIsEnabled(GL_SCISSOR_TEST);
	glGetIntegerv(GL_SCISSOR_BOX, box);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	glDisable(GL_SCISSOR_TEST);
	glViewport(0, 0, w, h);
	glGenTextures(2, textures);
	glGenFramebuffers(2, framebuffers);
	for (i = 0; i < 2; i++) {
		glBindTexture(GL_TEXTURE_2D, textures[i]);
		glTexImage2D(GL_TEXTURE_2D, 0, 0x8058 /* GL_RGBA8 */, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[i]);
		glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
		if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
			say("gb: a framebuffer of ours at %dx%d is not complete: no benchmark\n", w, h);
			goto restore;
		}
	}
	glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[0]);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[1]);
	began = now_us();
	for (i = 0; i < bench_times; i++) {
		glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}
	glFinish();
	took = now_us() - began;
	bytes = (unsigned long long)bench_times * (unsigned long long)w * (unsigned long long)h * 8;
	say("gb: copy %dx%d (read and write): x %u in %llu us, %llu MB/s; one copy %llu MB\n", w, h, bench_times,
	    (unsigned long long)took, took != 0 ? bytes * 1000000 / (took * 1048576) : 0,
	    (unsigned long long)w * (unsigned long long)h * 8 / 1048576);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[1]);
	glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
	began = now_us();
	for (i = 0; i < bench_times; i++) {
		glClear(GL_COLOR_BUFFER_BIT);
	}
	glFinish();
	took = now_us() - began;
	bytes = (unsigned long long)bench_times * (unsigned long long)w * (unsigned long long)h * 4;
	say("gb: clear %dx%d (write): x %u in %llu us, %llu MB/s; one clear %llu MB\n", w, h, bench_times,
	    (unsigned long long)took, took != 0 ? bytes * 1000000 / (took * 1048576) : 0,
	    (unsigned long long)w * (unsigned long long)h * 4 / 1048576);
restore:
	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was);
	glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	glScissor(box[0], box[1], box[2], box[3]);
	if (boxed) {
		glEnable(GL_SCISSOR_TEST);
	}
	glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
	glDeleteTextures(2, textures);
	glDeleteFramebuffers(2, framebuffers);
}

static void
frame_end(struct eagl *e, bool finished)
{
	static unsigned unfollowed;
	uint64_t before, waited, after;
	unsigned copied = 0, in_place = 0;

	clear_now(e);
	if (e->in_frame) {
		chain_batch_end(e, "frame end");        /* fix28 */
	}
	shots_at_frame_end(e);  /* (gltrace_shot=1) */
	shadow_look();          /* ios-sweet 0156: which surfaces the display swaps, and the panel's size */
	before = now_us();
	for (unsigned i = 0; i < e->image_count; i++) {
		if (e->images[i].target && e->images[i].drawn && e->images[i].mirror != 0) {
			target_to_surface(e, &e->images[i]);    /* (the GPU's copy: before what follows sends it out) */
			in_place++;
			glFlush();                              /* (also after a glFinish: the copy is new since) */
		}
		if (e->images[i].target && e->images[i].drawn && e->images[i].shared) {
			in_place++;
		}
	}
	if (in_place != 0 && !finished && wait_for_frames) {
		glFinish();             /* the display's driver reads the surface as soon as it is told of it */
	} else if (in_place != 0 && !finished && sync_frames) {
		/*
		 * The display's driver waits for the last submission that named the surface -- and Mesa's
		 * freedreno may still hold a batch back after glFlush, to merge it with the next (submit
		 * merging, for small submissions). A fence that is asked to flush and waited for not at all
		 * sends everything held back to the kernel now; the GPU is not waited for. (Taken once for
		 * the cause of frames with parts missing; that was drawing into the surface itself, see
		 * blit_targets.)
		 */
		GLsync sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

		if (sync != NULL) {
			(void)glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
			glDeleteSync(sync);
		}
	}
	waited = now_us();
	struct image *timed = timed_shot_due(e);       /* (glshot_every=SECONDS: taken below, once it is out) */
	for (unsigned i = 0; i < e->image_count; i++) {
		if (e->images[i].target && e->images[i].drawn) {
			copied += !e->images[i].shared && !e->images[i].private_target;
			target_to_surface(e, &e->images[i]);
			if (shown_texture != 0) {
				show_texture(e, &e->images[i]);
			}
		}
	}
	if (timed != NULL) {
		timed_shot_take(e, timed);
	}
	if (!e->in_frame) {
		return;
	}
	if (sweet_frame_mark != NULL) {
		sweet_frame_mark();     /* ios-sweet: the shim cleans the big host imports again at the next frame's first SUBMIT */
	}
	after = now_us();
	gpu_benchmark(e);         /* fix33: the GPU's own ceiling, once (glbench=N) */
	e->in_frame = false;
	e->frames++;
	{
		/*
		 * fix16: every frame's time (its first GL call to its hand-over), every 10 s: how many, and the 50th, 90th and
		 * 99th percentile and the longest, of the frames with something drawn (the lines every 20 frames show one in
		 * twenty), and how many took longer than a 60 Hz and an 90 Hz refresh.
		 */
		static unsigned bucket[101], n, over16, over11;
		static uint64_t since, longest;
		uint64_t took = after - e->began;

		if (e->draws > 0) {
			bucket[took / 1000 < 100 ? took / 1000 : 100]++;
			n++;
			over16 += took > 16667;
			over11 += took > 11111;
			longest = took > longest ? took : longest;
		}
		if (since == 0) {
			since = after;
		}
		if (after - since >= 10000000 && n != 0) {
			unsigned p[3] = { 0, 0, 0 }, want[3] = { n / 2, n * 9 / 10, n * 99 / 100 }, seen = 0;

			for (unsigned b = 0, k = 0; b <= 100 && k < 3; b++) {
				seen += bucket[b];
				while (k < 3 && seen > want[k]) {
					p[k++] = b;
				}
			}
			say("redwood-gl: frames in %llu ms: %u drawn; ms p50 %u p90 %u p99 %u, longest %llu us; %u over 16.7 ms, %u over "
			    "11.1 ms; %u one-colour draws made clears\n", (after - since) / 1000, n, p[0], p[1], p[2], longest, over16,
			    over11, solid_clears);
			say("redwood-gl: draws into the display scissored to their box: %u; not: %u no matrix, %u too many corners, %u "
			    "positions not floats, %u behind the eye, %u out of range; %u group draws\n", fit_yes, fit_no[0], fit_no[1],
			    fit_no[2], fit_no[3], fit_no[4], fit_no[5]);
			fit_yes = 0;
			memset(fit_no, 0, sizeof(fit_no));
			solid_clears = 0;
			memset(bucket, 0, sizeof(bucket));
			n = over16 = over11 = 0;
			longest = 0;
			since = after;
		}
	}
	if ((e->frames & 63) == 0) {
		/* kern.redwood.touch_lat (live), every 64 frames; boot-arg touch_lat=1 keeps it on */
		static int boot_value = -1;
		uint32_t live = 0;
		size_t live_size = sizeof(live);

		if (boot_value < 0) {
			boot_value = latency_lines;
		}
		if (sysctlbyname("kern.redwood.touch_lat", &live, &live_size, NULL, 0) == 0) {
			latency_lines = boot_value || live;
		}
	}
	if (latency_lines) {
		/* "tl: g FRAME began US ended US DRAWS": microseconds of mach_absolute_time (tools/latency.py) */
		say("tl: g %u began %llu ended %llu %u\n", e->frames, e->began, after, e->draws);
	}
	if (frame_lines) {
		/*
		 * One line a frame, for matching with a screen recording (the kernel's rec_ring, whose log
		 * says when it began in the same time): when the frame ended, in the kernel's time; what was
		 * drawn; into which of the display's surfaces and, of the first draw or clear into it, the
		 * scissor box -- CoreAnimation draws only what has changed, inside that box, and leaves the
		 * rest of the surface as it was --; and the draws of the blur whose radius varies.
		 */
		say("redwood-gl: f %u at %llu.%03llu s: %u draws, %u clears; display surface %u, %u draws into it, box %s %d,%d %dx%d; "
		    "vrd %u vrb %u; %u in place, %u copied; spans %u solid %u blended, ends %u %u; other %u %u\n", e->frames,
		    after / 1000000, after / 1000 % 1000, e->draws, e->clears, e->line.surface, e->line.into_display, e->line.boxed ? "on" : "off", e->line.box[0], e->line.box[1],
		    e->line.box[2], e->line.box[3], e->line.vrd, e->line.vrb, in_place, copied, e->line.solid_spans, e->line.blended_spans,
		    e->line.solid_ends, e->line.blended_ends, e->line.other_spans, e->line.other_ends);
		bzero(&e->line, sizeof(e->line));
		frame_functions(e);
	}
	if (in_place == 0 && copied == 0 && e->draws != 0 && unfollowed < 8) {
		/* (whatever it was drawn into is shown as it is, drawn or not: this is to be seen in the log) */
		unfollowed++;
		say("redwood-gl: frame %u: %u draws, and none into an IOSurface that is known here (framebuffer %u, texture %u)\n",
		    e->frames, e->draws, e->framebuffer, e->colour);
	}
	e->all_calls += e->calls;
	e->all_draws += e->draws;
	e->all_triangles += e->triangles;
	e->wait_us += waited - before;
	e->readback_us += after - waited;
	e->attach_us += e->attaching;
	e->flush_us += e->flushing;
	e->frame_us += after - e->began;
	if (e->calls > e->most_calls) {
		e->most_calls = e->calls;
	}
	if (e->triangles > e->most_triangles) {
		e->most_triangles = e->triangles;
	}
	if (e->frames <= 40 || (frame_stats && e->frames % 20 == 0)) {
		say("redwood-gl: frame %u: %u GL calls, %u draws, %u triangles, %u clears; %u textures refilled from IOSurfaces "
		    "(%llu KB); %u picture%s copied out, %u drawn in place; %llu us (%llu handing on, %llu waiting, %llu copying "
		    "out), %llu before it for the IOSurfaces\n", e->frames, e->calls, e->draws, e->triangles, e->clears, e->uploads,
		    e->upload_bytes >> 10, copied, copied == 1 ? "" : "s", in_place, after - e->began, e->flushing, waited - before,
		    after - waited, e->attaching);
		{
			/* fix14: what the GPU driver's shim cleaned from the caches since the last such line */
			static void (*flush_stats)(unsigned long long *, unsigned long long *);
			static bool looked;
			static unsigned long long last_bytes, last_submits;
			unsigned long long bytes = 0, submits = 0;

			if (!looked) {
				looked = true;
				flush_stats = (void (*)(unsigned long long *, unsigned long long *))dlsym(RTLD_DEFAULT,
				    "sweet_drm_host_flush_stats");
			}
			if (flush_stats != NULL) {
				flush_stats(&bytes, &submits);
				say("redwood-gl: cleaned from the caches since: %llu KB in %llu submits\n", (bytes - last_bytes) >> 10,
				    submits - last_submits);
				last_bytes = bytes;
				last_submits = submits;
			}
		}
	}
	if (e->frames == 30 || (frame_stats && e->frames % 200 == 0)) {
		summary(e);
	}
	census_report();
	if (e->frames == 600 && e->errors == 0) {
		check_errors = 0;
	}
	e->last_draws = e->draws;
	e->calls = e->draws = e->triangles = e->uploads = e->clears = 0;
	e->upload_bytes = e->attaching = e->flushing = 0;
}

#ifndef GL_BLEND
#define GL_BLEND                        0x0be2
#endif
/* (glframes=1) a draw of lines, into the display's picture or another: CoreAnimation fills glyphs span by span */
static void
count_spans(struct eagl *e, GLenum mode, GLsizei count)
{
	struct image *image;

	if (!frame_lines || mode != GL_LINES) {
		return;
	}
	if (e->framebuffer == 0 || e->colour == 0 || (image = image_of(e, e->colour)) == NULL || !image->target ||
	    image->width < 1000 || image->height < 2000) {
		e->line.other_spans++;
		e->line.other_ends += (unsigned)count;
		return;
	}
	if (glIsEnabled(GL_BLEND)) {
		e->line.blended_spans++;
		e->line.blended_ends += (unsigned)count;
	} else {
		e->line.solid_spans++;
		e->line.solid_ends += (unsigned)count;
	}
}

/* fix26: the shim's chain tag (sweet_drm_chain_tag): while a trace runs, what each SUBMIT draws into */
static void (*chain_tag_fn)(const char *);
static bool chain_tagged;

/*
 * fix33: the same tag on every SUBMIT, not only while a trace runs (glchain=1 in /var/sweet/glargs): the framebuffer,
 * the texture drawn into and its size, and how many draws the chain carries, so that each chain the kernel finds slow
 * (0172 names it by address) has a name. Nothing is forced to flush here: the chains stay the frames' own. One string
 * when the framebuffer changes, two stores a draw.
 */
static int chain_watch_on;
static void (*chain_watch_fn)(int);
static void (*chain_draws_fn)(unsigned long);
static unsigned chain_tag_framebuffer, chain_tag_texture;
static bool chain_watch_tagged;

static void
chain_tag(struct eagl *e)
{
	static bool looked, watching;
	char tag[160];
	GLint w = 0, h = 0;
	struct image *image;

	if (!looked) {
		looked = true;
		chain_tag_fn = (void (*)(const char *))dlsym(RTLD_DEFAULT, "sweet_drm_chain_tag");
		chain_watch_fn = (void (*)(int))dlsym(RTLD_DEFAULT, "sweet_drm_chain_watch");
		chain_draws_fn = (void (*)(unsigned long))dlsym(RTLD_DEFAULT, "sweet_drm_chain_draws");
	}
	if (chain_watch_on && chain_tag_fn != NULL && chain_watch_fn != NULL && chain_draws_fn != NULL) {
		if (!watching) {
			watching = true;
			chain_watch_fn(1);
			say("redwood-gl: glchain: a line for every SUBMIT, with its target and the draws it carries\n");
		}
		chain_draws_fn((unsigned long)e->draws);
		if (!chain_watch_tagged || e->framebuffer != chain_tag_framebuffer || e->colour != chain_tag_texture) {
			image = e->colour != 0 ? image_of(e, e->colour) : NULL;
			if (image != NULL) {
				w = image->width;
				h = image->height;
			} else if (e->colour != 0 && glIsTexture(e->colour)) {
				/*
				 * fix34: CoreAnimation's own offscreen textures are not images of ours, and fix33 named them
				 * "0x0": their size is asked of GL (bound, asked, the binding put back, as glshow does).
				 */
				GLint bound = 0;

				glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
				glBindTexture(GL_TEXTURE_2D, e->colour);
				glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
				glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
				glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
			}
			snprintf(tag, sizeof(tag), "frame %u fb %u tex %u %dx%d %s", e->frames + 1, e->framebuffer, e->colour,
			    w, h, image != NULL && image->surface != NULL ? "surface" : "texture");
			chain_tag_fn(tag);
			chain_watch_tagged = true;
			chain_tag_framebuffer = e->framebuffer;
			chain_tag_texture = e->colour;
		}
		return;
	}
	if (chain_tag_fn == NULL) {
		return;
	}
	if (!trace_placing) {
		if (chain_tagged) {
			chain_tag_fn(NULL);
			chain_tagged = false;
		}
		return;
	}
	(void)tag;                      /* (fix28: tagged per batch, at each change of framebuffer: chain_batch_end) */
}

/*
 * fix28: while a trace runs, every change of framebuffer ends the batch there and then (glFlush), with the tag naming
 * it -- framebuffer, texture, its size, the draws it holds -- so that each chain the kernel finds slow (0172) is one
 * batch of known draws. (Mesa sends a batch only when something needs what it drew: fix26's tags named the draw that
 * caused the sending, not what was sent.)
 */
static unsigned batch_first_draw;

static void
chain_batch_end(struct eagl *e, const char *why)
{
	char tag[160];
	GLint w = 0, h = 0;
	struct image *image = e->colour != 0 ? image_of(e, e->colour) : NULL;

	if (!trace_placing || chain_tag_fn == NULL) {
		batch_first_draw = e->draws + 1;
		return;
	}
	if (image != NULL) {
		w = image->width;
		h = image->height;
	}
	snprintf(tag, sizeof(tag), "frame %u batch into %u (texture %u, %d x %d) draws %u-%u (%s)", e->frames + 1, e->framebuffer,
	    e->colour, w, h, batch_first_draw, e->draws, why);
	chain_tag_fn(tag);
	chain_tagged = true;
	glFlush();
	batch_first_draw = e->draws + 1;
}

/* Something is about to be drawn into the framebuffer that is bound. */
static void
drawing(struct eagl *e)
{
	struct image *image;

	frame_begin(e);
	chain_tag(e);
	if (e->framebuffer != 0 && e->colour != 0 && (image = image_of(e, e->colour)) != NULL && image->target) {
		image->drawn = image->painted = true;
		if (frame_lines && image->width >= 1000 && image->height >= 2000) {
			/* the display's picture (a surface of its size): where this frame first draws into it */
			e->line.into_display++;
			if (!e->line.taken) {
				e->line.taken = true;
				e->line.boxed = glIsEnabled(GL_SCISSOR_TEST);
				glGetIntegerv(GL_SCISSOR_BOX, e->line.box);
				e->line.surface = IOSurfaceGetID(image->surface);
			}
		}
	}
}

/* ---- the entries written by hand ---------------------------------------------------------------- */

static void
my_glBindTexture(void *context, GLenum target, GLuint texture)
{
	struct eagl *e = context;
	struct image *image;

	EAGL_ENTER(e, 0x30);
	if (eagl_tracing) {
		eagl_trace("glBindTexture(%#x, %u)\n", target, texture);
	}
	glBindTexture(target, texture);
	if (target == GL_TEXTURE_2D && e->unit < 8) {
		e->bound[e->unit] = texture;
	}
	if (texture != 0 && e->image_count != 0 && (image = image_of(e, texture)) != NULL && !image->shared &&
	    (!image->target ? IOSurfaceGetSeed(image->surface) != image->seed || surface_changed(e, image) :
	    image->wrapped && !image->painted && surface_changed(e, image))) {
		image->quiet = 0;       /* fix44: changed (seed or sum): looked at every frame again */
		surface_to_texture(e, image);
	}
	EAGL_LEAVE(e, 0x30);
}

static void
my_glClear(void *context, GLbitfield mask)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x58);
	drawing(e);
	e->clears++;
	if (eagl_tracing) {
		eagl_trace("glClear(%#x)\n", mask);
	}
	clear_now(e);
	if ((mask & GL_COLOR_BUFFER_BIT) && e->colour != 0) {
		struct group_texture *g = group_of(e, e->colour);

		if (g != NULL) {
			g->state = GROUP_FRESH;         /* (a group about to be drawn: see group_draw_begin()) */
		}
	}
	if (e->colour != 0) {
		/* what is about to be cleared may be what the next draw reads: see reads_what_it_writes() */
		e->unclear = mask;
		e->unclear_boxed = glIsEnabled(GL_SCISSOR_TEST);
		glGetIntegerv(GL_SCISSOR_BOX, e->unclear_box);
		glGetFloatv(GL_COLOR_CLEAR_VALUE, e->unclear_colour);
	} else {
		glClear(mask);
	}
	EAGL_LEAVE(e, 0x58);
}

/* While calls are written down: what a draw has left in the middle of what it drew into, and near its top. */
#define GL_VIEWPORT             0x0ba2
#define GL_RENDERBUFFER         0x8d41
#define GL_RENDERBUFFER_BINDING 0x8ca7
#define GL_RGBA8                0x8058

/*
 * Pixels of what is drawn into, for the trace. glReadPixels straight from a framebuffer whose
 * colour is a texture made of a surface's memory has Mesa map that memory and unpack it on the
 * processor (util_format_b8g8r8a8_unorm_unpack), and that is where backboardd crashed every time
 * a trace read pixels back (rounds aj, ak, am). Here what is wanted is first copied by the GPU
 * (glBlitFramebuffer, as blit_targets does with those same textures every frame) into a
 * renderbuffer of ours, an ordinary one, and read from there. What is bound is put back.
 */
static void peek_bound(struct eagl *e, GLint x, GLint y, GLsizei w, GLsizei h, uint8_t *out);
static void
peek_pixels(struct eagl *e, GLint x, GLint y, GLsizei w, GLsizei h, uint8_t *out)
{
	if (w <= 0 || h <= 0) {
		return;
	}
	if (e->framebuffer == 0) {
		glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
		return;
	}
	peek_bound(e, x, y, w, h, out);
}

/* peek_pixels() from whatever framebuffer is bound for reading */
static void
peek_bound(struct eagl *e, GLint x, GLint y, GLsizei w, GLsizei h, uint8_t *out)
{
	GLint read = 0, draw = 0, buffer = 0, box[4];
	GLboolean boxed;

	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
	glGetIntegerv(GL_RENDERBUFFER_BINDING, &buffer);
	boxed = glIsEnabled(GL_SCISSOR_TEST);
	glGetIntegerv(GL_SCISSOR_BOX, box);
	if (e->peek == 0) {
		glGenFramebuffers(1, &e->peek);
		glGenRenderbuffers(1, &e->peek_colour);
	}
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, e->peek);
	if (w > e->peek_width || h > e->peek_height) {
		e->peek_width = w > e->peek_width ? w : e->peek_width;
		e->peek_height = h > e->peek_height ? h : e->peek_height;
		glBindRenderbuffer(GL_RENDERBUFFER, e->peek_colour);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, e->peek_width, e->peek_height);
		glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, e->peek_colour);
		glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)buffer);
	}
	if (boxed) {
		glDisable(GL_SCISSOR_TEST);     /* (the one test a blit goes through) */
	}
	glBlitFramebuffer(x, y, x + w, y + h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, e->peek);
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw);
	if (boxed) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(box[0], box[1], box[2], box[3]);
	}
}

/*
 * gltrace_shot=1 (with gltrace_place): pictures for the trace, as the GPU has them. At the end of the first and the
 * last frame traced, the display's picture (whole, made smaller until it fits, and the place traced at its full
 * size); at the end of each traced frame, the first texture of each draw listed there that was not taken yet (up to
 * SHOT_TEXTURES of them). Each into /var/tmp/sweetshot-N.txt (the outbox takes /var/tmp/sweet*): a line saying what
 * it is, then its pixels (red, green, blue, opacity; rows from the bottom up, as OpenGL has them) compressed by zlib,
 * in base64. Read through peek_bound() (a copy by the GPU first: no unpacking of a surface's memory).
 */
#define SHOT_TEXTURES   8
#define SHOT_MAX        32
#define SHOT_BYTES      (800u << 10)    /* of base64 at most: what the outbox keeps of a file is its last 1 MB */
static int trace_shot;
static int gpu_only_on = 1;                     /* glgpuonly=0: CoreAnimation's own surfaces cleaned from the caches too */
static unsigned shots_taken;
static uint64_t shot_every, shot_next;          /* glshot_every= (timed_shot_due) */
static unsigned shot_draws = 40;                   /* glshot_draws=: a frame with at least that many draws */
static unsigned shot_budget = 500u << 10;      /* (base64 bytes a picture when timed: smaller than SHOT_BYTES) */
static unsigned shot_step = 1;                  /* the first one pixel in how many tried (shot_take): 1, 2, 4... */
static struct { GLuint texture; GLsizei width, height; bool taken; } shot_want[SHOT_TEXTURES];
static unsigned shot_wanted;

static bool
texture_pixels(struct eagl *e, GLuint texture, GLint x, GLint y, GLsizei w, GLsizei h, uint8_t *out)
{
	GLint read = 0;
	bool readable;

	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
	if (e->reader == 0) {
		glGenFramebuffers(1, &e->reader);
	}
	glBindFramebuffer(GL_READ_FRAMEBUFFER, e->reader);
	glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	readable = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == 0x8cd5;   /* GL_FRAMEBUFFER_COMPLETE */
	if (readable) {
		peek_bound(e, x, y, w, h, out);
	}
	glBindFramebuffer(GL_READ_FRAMEBUFFER, e->reader);
	glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
	return readable;
}

static void
shot_take(struct eagl *e, const char *what, GLuint texture, GLint x, GLint y, GLsizei w, GLsizei h)
{
	static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	uint8_t *all, *small = NULL, *packed = NULL;
	uLongf packed_size = 0;
	unsigned step = shot_step;
	char path[64];
	FILE *f;

	if (shots_taken >= SHOT_MAX || w <= 0 || h <= 0 || (all = malloc((size_t)w * (size_t)h * 4)) == NULL) {
		return;
	}
	if (!texture_pixels(e, texture, x, y, w, h, all)) {
		say("gl-at: shot of %s, texture %u (%d x %d): it cannot be read (not a picture a framebuffer takes)\n", what,
		    texture, w, h);
		free(all);
		return;
	}
	for (; step <= 16; step *= 2) {
		size_t sw = (size_t)w / step, sh = (size_t)h / step, n = sw * sh * 4;

		free(small);
		free(packed);
		small = malloc(n);
		packed_size = compressBound((uLong)n);
		packed = malloc(packed_size);
		if (small == NULL || packed == NULL) {
			break;
		}
		for (size_t r = 0; r < sh; r++) {
			for (size_t c = 0; c < sw; c++) {
				memcpy(small + (r * sw + c) * 4, all + ((r * step) * (size_t)w + c * step) * 4, 4);
			}
		}
		if (compress2(packed, &packed_size, small, (uLong)n, 1) != Z_OK) {     /* (fast: a picture took 3 s at 6) */
			packed_size = 0;
			break;
		}
		if ((packed_size + 2) / 3 * 4 <= (shot_every != 0 ? shot_budget : SHOT_BYTES)) {
			break;
		}
	}
	free(all);
	snprintf(path, sizeof(path), "/var/tmp/sweetshot-%02u.txt", shots_taken);
	if (packed_size != 0 && step <= 16 && small != NULL && (f = fopen(path, "w")) != NULL) {
		fprintf(f, "sweetshot %u: frame %u, %s: texture %u at %d,%d, %d x %d, one pixel in %u (%d x %d kept); RGBA rows "
		    "bottom up, zlib, %lu bytes, base64:\n", shots_taken, e->frames + 1, what, texture, x, y, w, h, step,
		    w / (int)step, h / (int)step, (unsigned long)packed_size);
		for (uLongf i = 0; i < packed_size; i += 3) {
			uint32_t v = (uint32_t)packed[i] << 16 | (i + 1 < packed_size ? (uint32_t)packed[i + 1] << 8 : 0) |
			    (i + 2 < packed_size ? packed[i + 2] : 0);

			fputc(digits[v >> 18 & 63], f);
			fputc(digits[v >> 12 & 63], f);
			fputc(i + 1 < packed_size ? digits[v >> 6 & 63] : '=', f);
			fputc(i + 2 < packed_size ? digits[v & 63] : '=', f);
			if (i % 57 == 54) {
				fputc('\n', f);
			}
		}
		fprintf(f, "\nsweetshot %u end\n", shots_taken);
		fclose(f);
		say("gl-at: shot %u: %s, texture %u at %d,%d, %d x %d (one pixel in %u): %s\n", shots_taken, what, texture, x, y,
		    w, h, step, path);
		shots_taken++;
	}
	free(small);
	free(packed);
}

/* (trace_placed_draw) a draw listed: its first texture, to be taken at the end of the frame */
static void
shot_note(GLuint texture, GLint width, GLint height)
{
	if (!trace_shot || texture == 0 || width < 16 || height < 16 || shot_wanted >= SHOT_TEXTURES) {
		return;
	}
	for (unsigned i = 0; i < shot_wanted; i++) {
		if (shot_want[i].texture == texture) {
			return;
		}
	}
	shot_want[shot_wanted].texture = texture;
	shot_want[shot_wanted].width = width;
	shot_want[shot_wanted].height = height;
	shot_want[shot_wanted].taken = false;
	shot_wanted++;
}

/*
 * glshot_every=SECONDS (glshot_from=SECONDS, 60 if not given): from that long after the window server started, at
 * most every SECONDS, the display's picture as drawn, and the panel-sized copy of it the display is given (0156's
 * shadow), once that copy is made; up to SHOT_MAX pictures in all. For what shows only now and then: the status bar's
 * clock in each says when it was.
 */

static struct image *
timed_shot_due(struct eagl *e)
{
	struct image *display = NULL;
	uint64_t now;

	if (shot_every == 0 || shots_taken + 2 > SHOT_MAX || !e->in_frame || e->draws < shot_draws ||
	    (now = now_us()) < shot_next) {
		return NULL;
	}
	for (unsigned i = 0; i < e->image_count; i++) {
		struct image *image = &e->images[i];

		if (image->target && image->drawn && (display == NULL ||
		    (uint64_t)image->width * (uint64_t)image->height > (uint64_t)display->width * (uint64_t)display->height)) {
			display = image;
		}
	}
	if (display != NULL && display->width >= 600) {
		shot_next = now + shot_every;
		return display;
	}
	return NULL;
}

static void
timed_shot_take(struct eagl *e, struct image *display)
{
	/* fix13: only frames with motion in them (glshot_draws=, 40 draws by default; fix12's went to a still screen), the
	 * whole picture small and its left part at full size (the bars are at the left edge of what moves) */
	shot_budget = 300u << 10;
	shot_step = 4;
	shot_take(e, "the display's picture (glshot_every)", display->texture, 0, 0, display->width, display->height);
	shot_budget = 900u << 10;
	shot_step = 1;
	shot_take(e, "the display's picture, its left part (glshot_every)", display->texture, 0, 0,
	    display->width > 360 ? 360 : display->width, display->height);
}

/* (frame_end) the pictures of a traced frame */
static void
shots_at_frame_end(struct eagl *e)
{
	struct image *display = NULL;

	if (!trace_shot || !trace_placing || !e->in_frame) {
		return;                 /* (a frame can be flushed more than once: its pictures are taken at the first) */
	}
	for (unsigned i = 0; i < shot_wanted; i++) {
		if (!shot_want[i].taken) {
			shot_want[i].taken = true;
			shot_take(e, "the first texture of a draw listed", shot_want[i].texture, 0, 0, shot_want[i].width,
			    shot_want[i].height);
		}
	}
	if (trace_left != trace_frames - 1 && trace_left != 0) {
		return;
	}
	for (unsigned i = 0; i < e->image_count; i++) {
		struct image *image = &e->images[i];

		if (image->target && image->drawn && (display == NULL ||
		    (uint64_t)image->width * (uint64_t)image->height > (uint64_t)display->width * (uint64_t)display->height)) {
			display = image;
		}
	}
	if (display == NULL) {
		return;
	}
	shot_take(e, "the display's picture", display->texture, 0, 0, display->width, display->height);
	{
		/* the place traced, at full size: its columns, and its rows counted from the top and from the bottom */
		GLint x0 = (GLint)trace_place[0], x1 = (GLint)trace_place[2], y0 = (GLint)trace_place[1], y1 = (GLint)trace_place[3];
		GLint low = y0 < display->height - y1 ? y0 : display->height - y1, high = y1 > display->height - y0 ? y1 :
		    display->height - y0;

		x0 = x0 < 0 ? 0 : x0;
		x1 = x1 > display->width ? display->width : x1;
		low = low < 0 ? 0 : low;
		high = high > display->height ? display->height : high;
		if (x1 > x0 && high > low) {
			shot_take(e, "the display's picture, the place traced", display->texture, x0, low, x1 - x0, high - low);
		}
	}
}

static void
trace_pixels(struct eagl *e)
{
	GLint view[4] = { 0, 0, 0, 0 };
	uint8_t middle[4] = { 0, 0, 0, 0 }, low[4] = { 0, 0, 0, 0 }, *all;
	unsigned lit = 0, left = ~0u, bottom = ~0u, right = 0, top = 0;

	glGetIntegerv(GL_VIEWPORT, view);
	peek_pixels(e, view[0] + view[2] / 2, view[1] + view[3] / 2, 1, 1, middle);
	peek_pixels(e, view[0] + view[2] / 2, view[1] + view[3] / 8, 1, 1, low);
	/* ... and how much of the picture is anything but black, and where */
	if (trace_lit && view[2] > 0 && view[3] > 0 && (all = malloc((size_t)view[2] * (size_t)view[3] * 4)) != NULL) {
		peek_pixels(e, view[0], view[1], view[2], view[3], all);
		for (unsigned y = 0; y < (unsigned)view[3]; y++) {
			const uint8_t *row = all + (size_t)y * (size_t)view[2] * 4;

			for (unsigned x = 0; x < (unsigned)view[2]; x++) {
				if (row[4 * x] | row[4 * x + 1] | row[4 * x + 2]) {
					lit++;
					left = x < left ? x : left;
					right = x > right ? x : right;
					bottom = y < bottom ? y : bottom;
					top = y > top ? y : top;
				}
			}
		}
		free(all);
	}
	eagl_trace("    framebuffer %u (%d x %d): middle %u %u %u %u, an eighth up %u %u %u %u (red green blue alpha); %u pixels "
	    "not black, within %d,%d to %d,%d%s\n", e->framebuffer, view[2], view[3], middle[0], middle[1], middle[2], middle[3],
	    low[0], low[1], low[2], low[3], lit, lit ? (int)left : 0, lit ? (int)bottom : 0, (int)right, (int)top,
	    glGetError() ? " (not readable)" : "");
}

#define GL_TEXTURE_INTERNAL_FORMAT      0x1003
#define GL_TEXTURE_WRAP_S               0x2802
#define GL_TEXTURE_WRAP_T               0x2803
#define GL_TEXTURE_MAG_FILTER           0x2800
#define GL_TEXTURE0                     0x84c0
#define GL_UNSIGNED_SHORT               0x1403
#define GL_FLOAT                        0x1406
#define GL_HALF_FLOAT                   0x140b

static float half_float(uint16_t half);

#define GL_ACTIVE_UNIFORMS              0x8b86
#define GL_ACTIVE_UNIFORM_MAX_LENGTH    0x8b87
#define GL_FLOAT_VEC2                   0x8b50
#define GL_FLOAT_VEC3                   0x8b51
#define GL_FLOAT_VEC4                   0x8b52
#define GL_FLOAT_MAT2                   0x8b5a
#define GL_FLOAT_MAT3                   0x8b5b
#define GL_FLOAT_MAT4                   0x8b5c

/* How many numbers a uniform of this type is made of (0: not one of floats). */
static unsigned
uniform_floats(GLenum type)
{
	switch (type) {
	case GL_FLOAT:          return 1;
	case GL_FLOAT_VEC2:     return 2;
	case GL_FLOAT_VEC3:     return 3;
	case GL_FLOAT_VEC4:     return 4;
	case GL_FLOAT_MAT2:     return 4;
	case GL_FLOAT_MAT3:     return 9;
	case GL_FLOAT_MAT4:     return 16;
	default:                return 0;
	}
}

/*
 * gltrace_uniforms=1: what the program of a traced draw was given, by the names its shaders use
 * (coord_arg, texmat0, ...). CoreAnimation sets them by number, and a number says nothing; this
 * asks the program itself what it has and what is in it.
 */
static void
trace_uniforms(struct eagl *e)
{
	GLint count = 0, longest = 0;

	glGetProgramiv(e->program, GL_ACTIVE_UNIFORMS, &count);
	glGetProgramiv(e->program, GL_ACTIVE_UNIFORM_MAX_LENGTH, &longest);
	for (GLint i = 0; i < count; i++) {
		char name[128] = "", line[400] = "";
		GLint size = 0, place;
		GLenum type = 0;
		unsigned floats;
		size_t used = 0;

		if (longest >= (GLint)sizeof(name)) {
			break;
		}
		glGetActiveUniform(e->program, (GLuint)i, (GLsizei)sizeof(name), NULL, &size, &type, name);
		place = glGetUniformLocation(e->program, name);
		if (place < 0) {
			continue;
		}
		if ((floats = uniform_floats(type)) == 0) {
			GLint whole[4] = { 0 };

			glGetUniformiv(e->program, place, whole);
			eagl_trace("      %s (%d) = %d\n", name, place, whole[0]);
			continue;
		}
		for (GLint k = 0; k < size && k < 8 && used < sizeof(line) - 80; k++) {
			GLfloat values[16] = { 0 };

			glGetUniformfv(e->program, place + k, values);
			if (size > 1) {
				used += (size_t)snprintf(line + used, sizeof(line) - used, " [%d]", k);
			}
			for (unsigned c = 0; c < floats; c++) {
				used += (size_t)snprintf(line + used, sizeof(line) - used, " %.6g", (double)values[c]);
			}
		}
		eagl_trace("      %s (%d) =%s\n", name, place, line);
	}
}

/*
 * gltrace_shaders=1: the text of the shaders the program of a traced draw is made of, the first
 * time that program draws. A program's number says nothing by itself, and CoreAnimation's own
 * shaders are what tells what a draw means; the text is the one my_glShaderSource() kept.
 */
static void
trace_program(struct eagl *e)
{
	static GLuint told[64];
	static unsigned telling;
	GLuint shaders[8] = { 0 };
	GLsizei count = 0;

	for (unsigned i = 0; i < telling; i++) {
		if (told[i] == e->program) {
			return;
		}
	}
	if (telling < sizeof(told) / sizeof(told[0])) {
		told[telling++] = e->program;
	}
	glGetAttachedShaders(e->program, (GLsizei)(sizeof(shaders) / sizeof(shaders[0])), &count, shaders);
	for (GLsizei i = 0; i < count; i++) {
		const char *text = e->sources[shaders[i] % 256];
		size_t length = text != NULL ? strlen(text) : 0;

		eagl_trace("    program %u, shader %u, %zu characters:\n", e->program, shaders[i], length);
		for (size_t at = 0; at < length; at += 900) {
			write(gl_log_fd, text + at, length - at < 900 ? length - at : 900);
		}
		if (length > 0 && text[length - 1] != '\n') {
			write(gl_log_fd, "\n", 1);
		}
	}
}

/*
 * What a draw that is being written down is made of: the texture on the first unit, and the
 * first corners as CoreAnimation has them in its arrays (place, colour, place in the texture).
 */
static void
trace_draw(struct eagl *e, GLenum type, const void *indices, GLint first, GLsizei count)
{
	char textures[160] = "";
	size_t used = 0;

	if (trace_shaders) {
		trace_program(e);
	}
	if (trace_uniforms_on) {
		trace_uniforms(e);
	}

	for (unsigned unit = 0; unit < 4; unit++) {
		GLint width = 0, height = 0, format = 0, wrap_s = 0, wrap_t = 0, filter = 0;

		if (e->bound[unit] == 0) {
			continue;
		}
		glActiveTexture(GL_TEXTURE0 + unit);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
		/* ... and how it is read past its edges and between its pixels, which is where a picture
		   taken from the edge of another goes wrong */
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &wrap_s);
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &wrap_t);
		glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &filter);
		used += (size_t)snprintf(textures + used, sizeof(textures) - used, " [%u] %u (%d x %d, %#x, wrap %#x/%#x, mag %#x)",
		    unit, e->bound[unit], width, height, (unsigned)format, (unsigned)wrap_s, (unsigned)wrap_t, (unsigned)filter);
	}
	glActiveTexture(GL_TEXTURE0 + e->unit);
	eagl_trace("    program %u, framebuffer %u (into texture %u), textures%s\n", e->program, e->framebuffer, e->colour, textures);
	for (GLsizei i = 0; i < count && i < trace_corners; i++) {
		unsigned vertex = indices == NULL ? (unsigned)(first + i) : type == GL_UNSIGNED_SHORT ?
		    ((const uint16_t *)indices)[i] : type == GL_UNSIGNED_BYTE ? ((const uint8_t *)indices)[i] :
		    ((const uint32_t *)indices)[i];
		char line[200] = "";
		size_t used = 0;

		for (unsigned a = 0; a < 3 && used < sizeof(line) - 60; a++) {
			const uint8_t *at = e->arrays[a].pointer;
			GLint size = e->arrays[a].size > 4 ? 4 : e->arrays[a].size;

			if (at == NULL || size <= 0) {
				continue;
			}
			at += (size_t)vertex * (size_t)(e->arrays[a].stride ? e->arrays[a].stride :
			    size * (e->arrays[a].type == GL_FLOAT ? 4 : e->arrays[a].type == GL_HALF_FLOAT ? 2 : 1));
			used += (size_t)snprintf(line + used, sizeof(line) - used, " [%u]", a);
			for (GLint c = 0; c < size; c++) {
				if (e->arrays[a].type == GL_FLOAT) {
					float value;

					memcpy(&value, at + 4 * c, 4);
					used += (size_t)snprintf(line + used, sizeof(line) - used, " %.5g", (double)value);
				} else if (e->arrays[a].type == GL_HALF_FLOAT) {
					/* (a layer's colour comes this way: four half floats, not four bytes) */
					uint16_t half;

					memcpy(&half, at + 2 * c, 2);
					used += (size_t)snprintf(line + used, sizeof(line) - used, " %.4g",
					    (double)half_float(half));
				} else {
					used += (size_t)snprintf(line + used, sizeof(line) - used, " %u", at[c]);
				}
			}
		}
		eagl_trace("    corner %u:%s\n", vertex, line);
	}
}

#define GL_BLEND                        0x0be2
#define GL_BLEND_DST_RGB                0x80c8
#define GL_BLEND_SRC_RGB                0x80c9

static float
half_float(uint16_t half)
{
	int exponent = half >> 10 & 31;
	float value = exponent == 0 ? (float)(half & 1023) / 1024 / 16384 :
	    (1 + (float)(half & 1023) / 1024) * (exponent >= 15 ? (float)(1u << (exponent - 15)) : 1 / (float)(1u << (15 - exponent)));

	return half & 0x8000 ? -value : value;
}

/* gltrace_place: a line about a draw, if any of its first corners is inside the rectangle (or the rectangle inside them). */
static void
trace_placed_draw(struct eagl *e, GLenum mode, GLenum type, const void *indices, GLint first, GLsizei count)
{
	float low[2] = { 1e9f, 1e9f }, high[2] = { -1e9f, -1e9f }, colour[4] = { 0, 0, 0, 0 }, where[2] = { 0, 0 };
	GLint blend[2] = { 0, 0 }, scissor[4] = { 0, 0, 0, 0 };
	char textures[160] = "";
	size_t used = 0;

	if (trace_shaders) {
		trace_program(e);               /* (gltrace_shaders=1: the text of each program as it first draws here) */
	}
	if (trace_uniforms_on) {
		trace_uniforms(e);              /* (gltrace_uniforms=1: and what it was given) */
	}

	if (e->arrays[0].pointer == NULL || e->arrays[0].type != GL_FLOAT) {
		return;
	}
	for (GLsizei i = 0; i < count && i < 96; i++) {
		unsigned vertex = indices == NULL ? (unsigned)(first + i) : type == GL_UNSIGNED_SHORT ?
		    ((const uint16_t *)indices)[i] : type == GL_UNSIGNED_BYTE ? ((const uint8_t *)indices)[i] :
		    ((const uint32_t *)indices)[i];
		const uint8_t *at = (const uint8_t *)e->arrays[0].pointer + (size_t)vertex * (size_t)e->arrays[0].stride;
		float place[2];

		memcpy(place, at, sizeof(place));
		for (unsigned axis = 0; axis < 2; axis++) {
			low[axis] = place[axis] < low[axis] ? place[axis] : low[axis];
			high[axis] = place[axis] > high[axis] ? place[axis] : high[axis];
		}
		if (i == 0) {
			if (e->arrays[1].pointer != NULL && e->arrays[1].type == GL_HALF_FLOAT) {
				uint16_t halves[4];

				memcpy(halves, (const uint8_t *)e->arrays[1].pointer + (size_t)vertex * (size_t)e->arrays[1].stride, 8);
				for (unsigned part = 0; part < 4; part++) {
					colour[part] = half_float(halves[part]);
				}
			}
			if (e->arrays[2].pointer != NULL && e->arrays[2].type == GL_FLOAT) {
				memcpy(where, (const uint8_t *)e->arrays[2].pointer + (size_t)vertex * (size_t)e->arrays[2].stride, 8);
			}
		}
	}
	if (low[0] > trace_place[2] || high[0] < trace_place[0] || low[1] > trace_place[3] || high[1] < trace_place[1]) {
		return;
	}
	trace_listed = 1;
	trace_middle[0] = (low[0] + high[0]) / 2;
	trace_middle[1] = (low[1] + high[1]) / 2;
	for (unsigned unit = 0; unit < 4; unit++) {
		GLint width = 0, height = 0, format = 0;
		struct image *image;

		if (e->bound[unit] == 0) {
			continue;
		}
		glActiveTexture(GL_TEXTURE0 + unit);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
		image = image_of(e, e->bound[unit]);
		if (unit == 0) {
			shot_note(e->bound[unit], width, height);
		}
		used += (size_t)snprintf(textures + used, sizeof(textures) - used, " [%u] %u (%d x %d, %#x%s)", unit, e->bound[unit],
		    width, height, (unsigned)format, image == NULL ? "" : image->shared ? ", a surface's memory" :
		    image->wrapped ? ", a copy of wrapped memory" : ", a copy of a surface");
	}
	glActiveTexture(GL_TEXTURE0 + e->unit);
	glGetIntegerv(GL_BLEND_SRC_RGB, &blend[0]);
	glGetIntegerv(GL_BLEND_DST_RGB, &blend[1]);
	glGetIntegerv(GL_SCISSOR_BOX, scissor);
	say("gl-at: frame %u draw %u into %u (texture %u): %s of %d from %g,%g to %g,%g; program %u; textures%s; colour %g %g %g "
	    "%g; in the texture at %g,%g; blend %s %#x %#x; scissor %s %d,%d %dx%d\n", e->frames + 1, e->draws, e->framebuffer,
	    e->colour, mode == GL_TRIANGLES ? "triangles" : mode == 1 ? "lines" : "strips", count, (double)low[0], (double)low[1],
	    (double)high[0], (double)high[1], e->program, textures, (double)colour[0], (double)colour[1], (double)colour[2],
	    (double)colour[3], (double)where[0], (double)where[1], glIsEnabled(GL_BLEND) ? "on" : "off", blend[0], blend[1],
	    glIsEnabled(GL_SCISSOR_TEST) ? "on" : "off", scissor[0], scissor[1], scissor[2], scissor[3]);
}

/* gltrace_look: the pixel a listed draw has left in the middle of itself (the matrix is CoreAnimation's, the last it gave). */
static void
trace_placed_look(struct eagl *e)
{
	static const GLfloat identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	const GLfloat *m = e->matrix != NULL ? e->matrix : identity;
	float x = m[0] * trace_middle[0] + m[4] * trace_middle[1] + m[12];
	float y = m[1] * trace_middle[0] + m[5] * trace_middle[1] + m[13];
	float w = m[3] * trace_middle[0] + m[7] * trace_middle[1] + m[15];
	GLint view[4] = { 0, 0, 0, 0 };
	uint8_t pixel[4] = { 0, 0, 0, 0 };
	int px, py;

	trace_listed = 0;
	if (!trace_look || w == 0) {
		return;
	}
	glGetIntegerv(GL_VIEWPORT, view);
	px = view[0] + (int)((x / w + 1) / 2 * (float)view[2]);
	py = view[1] + (int)((y / w + 1) / 2 * (float)view[3]);
	peek_pixels(e, px, py, 1, 1, pixel);
	say("gl-at:     it left %u %u %u %u (red green blue alpha) at %d,%d of the framebuffer%s\n", pixel[0], pixel[1], pixel[2],
	    pixel[3], px, py, glGetError() ? " (not readable)" : "");
}

static unsigned
triangles_of(GLenum mode, GLsizei count)
{
	return mode == GL_TRIANGLES ? (unsigned)count / 3 : (mode == GL_TRIANGLE_STRIP || mode == GL_TRIANGLE_FAN) &&
	       count > 2 ? (unsigned)count - 2 : 0;
}

/*
 * CoreAnimation's OpenGL ES renderer draws the last of its ninety "functions" (0x59, "cst" in the
 * table its Metal renderer names its shaders by; no textures of its own by that table) with no
 * program at all: glUseProgram(0), and then the draw. On iOS's library that may have meant
 * something; in OpenGL ES it draws nothing, and what goes that way is missing from the picture:
 * the lock screen's wallpaper, and the clock that is that wallpaper seen through its digits.
 * Here such a draw is made with a program of ours, the plainest there could be: CoreAnimation's
 * own vertex arrays (position 0, colour 1, texture coordinates 2, the latter in the texture's
 * pixels), the matrix it gives every program of its own (always from one place of its: that
 * place is read), and the colour times the texture on the first unit. With that the lock screen
 * has its wallpaper and its clock, and the home screen is as it was.
 * Only draws with a texture bound are treated so. CoreAnimation also makes draws with no program
 * and no texture, over the whole of a surface, several a frame: given the colour alone
 * (glplain=2) they paint the screen white, so whatever they are for, it is not that; they are
 * left to draw nothing, as before. What the function is on the Metal side was not found out.
 */
#define GL_VERTEX_SHADER                0x8b31
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED  0x8622

static const char plain_vertex[] =
    "#version 300 es\n"
    "uniform highp mat4 vertex_matrix;\n"
    "in highp vec4 vertex_position;\n"
    "in lowp vec4 vertex_color;\n"
    "in highp vec2 vertex_texcoord0;\n"
    "out lowp vec4 color;\n"
    "out highp vec2 texcoord;\n"
    "void main() {\n"
    "  gl_Position = vertex_matrix * vertex_position;\n"
    "  color = vertex_color;\n"
    "  texcoord = vertex_texcoord0;\n"
    "}\n";
static const char plain_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform lowp float textured;\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "out lowp vec4 result;\n"
    "void main() {\n"
    "  result = textured > 0.5 ? color * texture(texture0, texcoord / vec2(textureSize(texture0, 0))) : color;\n"
    "}\n";

/*
 * One kind of them has a second texture, on the second unit: a table, one row of pixels (seen:
 * 256 of two parts, brightness and opacity). What is drawn so is the home indicator, the bar at
 * the bottom of the screen that is light over dark pictures and dark over light ones. It is a
 * filter of CoreAnimation's own, "homeAffordanceBase", which its OpenGL ES renderer has no
 * program for: it binds what is behind the bar and the table, and draws with none; the filter's
 * three numbers (inputAddWhite, inputAmount, inputOverlayOpacity) it hands to no one. What the
 * filter does is CoreAnimation's software renderer's to say, and this is the same arithmetic:
 *   the table's entry for the brightness of what is behind, plus the white added, times the
 *   amount; that over what is behind; and the result laid over itself in "overlay" mode at the
 *   overlay's opacity.
 * The three numbers are the ones with which this gives the software renderer's bar on the
 * phone, 153 of 255 over black and 63 over white: 0.284, 1 and 0.31. (MaterialKit's defaults
 * for its "thin" bar would be 0.373, 0.31 and 0.4, and give neither.)
 */
static const char table_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform lowp sampler2D table;\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "out lowp vec4 result;\n"
    "const mediump float white = .284, amount = 1., overlay = .31;\n"
    "void main() {\n"
    "  mediump vec4 behind = texture(texture0, texcoord / vec2(textureSize(texture0, 0)));\n"
    "  mediump vec4 entry = texture(table, vec2(dot(behind.rgb, vec3(.2125, .7154, .0721)), .5));\n"
    "  mediump vec4 bar = clamp(entry + vec4(vec3(white), 1.), 0., 1.) * amount;\n"
    "  mediump vec4 under = behind * (1. - bar.a) + bar;\n"
    "  mediump vec4 over = under * overlay;\n"
    "  mediump vec3 dark = 2. * under.rgb * over.rgb;\n"
    "  mediump vec3 light = over.a * under.a - 2. * (under.a - under.rgb) * (over.a - over.rgb);\n"
    "  mediump vec3 both = mix(dark, light, step(under.a * .5, under.rgb));\n"
    "  mediump float opacity = over.a + under.a * (1. - over.a);\n"
    "  result = vec4(clamp(both + over.rgb * (1. - under.a) + under.rgb * (1. - over.a), 0., opacity), opacity);\n"
    "}\n";

/*
 * Two more are told apart by the "function" itself, which CoreAnimation's context has in a known
 * place while it draws (and which our library in the window server hands over with the context:
 * redwood_gl_function_values() below, called from inject.c). Both take a colour matrix, four
 * columns and what is added, the numbers function_values[] keeps.
 *
 *   "vcm" (45), the filter vibrantColorMatrix: the layer is not drawn, it says how much of the
 *   matrix is applied to what is behind it. The lock screen has two: a gradient over the whole
 *   screen, opaque red at the top and clear at the bottom, under which the wallpaper is toned
 *   down for the clock to be read; and the clock itself, through whose digits the wallpaper
 *   comes out nearly white. Drawn as a picture, the first was a red veil over the wallpaper.
 *   What the filter does is CoreAnimation's software renderer's to say (tex_vibrant_color_matrix:
 *   the matrix over what is there, tex_color_matrix_4x4_bias, and tex_mix by the layer's alpha);
 *   the matrix arithmetic is also in the OpenGL ES renderer's own shaders, colorMatrix4x4Bias.
 *   What is there is read with EXT_shader_framebuffer_fetch.
 *
 *   "c4p" (20), the filter colorMatrix told that its input is premultiplied
 *   (inputPremultipliedValues): the matrix over the layer's pixels as they are. The clock's
 *   digits pass through one that keeps nothing but red as alpha ("colorToAlphaMask") before they
 *   are that mask; drawn as they were, they stayed white.
 */
#define FUNCTION_MATRIX_PREMULTIPLIED   20
#define FUNCTION_DOWNSAMPLE_8           28
#define FUNCTION_VARIABLE_DOWNSAMPLE    38
#define FUNCTION_VARIABLE_BLUR          39
#define FUNCTION_SHADOW_BLUR            40
#define FUNCTION_VIBRANT_MATRIX         45

static const char vibrant_fragment[] =
    "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform mediump vec4 colours[5];\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "layout(location = 0) inout highp vec4 result;\n"
    "void main() {\n"
    "  mediump vec4 layer = color * texture(texture0, texcoord / vec2(textureSize(texture0, 0)));\n"
    "  mediump vec4 behind = result, s = behind;\n"
    "  s.rgb = s.rgb / max(s.a, .005);\n"
    "  s = s.r * colours[0] + s.g * colours[1] + s.b * colours[2] + s.a * colours[3] + colours[4];\n"
    "  s.a = clamp(s.a, 0., 1.);\n"
    "  s.rgb = clamp(s.rgb * s.a, 0., 1.);\n"
    "  result = mix(behind, s, layer.a);\n"
    "}\n";
static const char masking_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform mediump vec4 colours[5];\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "out lowp vec4 result;\n"
    "void main() {\n"
    "  mediump vec4 s = color * texture(texture0, texcoord / vec2(textureSize(texture0, 0)));\n"
    "  result = clamp(s.r * colours[0] + s.g * colours[1] + s.b * colours[2] + s.a * colours[3] + colours[4], 0., 1.);\n"
    "}\n";

/*
 *   "ds8" (28): a picture made eight times smaller in one go, the first step of a blur of what is
 *   behind a layer (capture_backdrop()). Its numbers are four places, one and three pixels of the
 *   picture away each way: with the four of them mirrored in both directions, sixteen samples of
 *   four pixels each, they are the sixty-four pixels that become one. (CoreAnimation's own shaders
 *   for four and for six samples are of that kind; for this one the OpenGL ES renderer has none.)
 *   Drawn as it was given, one sample in the middle, four pixels of the sixty-four made the one:
 *   what is blurred after that shimmers when it moves.
 *   The colour of the corners is not the picture's to take: CoreAnimation's own shaders for four
 *   and for six samples do not touch it, and it is the layer's opacity, which it applies where the
 *   layer is laid on the screen. Multiplied in here, what was captured came out at the opacity of
 *   the layer that asked for it -- 0.45 for the translucent minus on a jiggling icon -- and
 *   everything made of it after, the blur, the curve of brightness and the colour matrix, worked
 *   on a picture too dark: the minus came out stained with what was behind it instead of the
 *   light grey it is on a phone.
 */
/*
 *   "sb3" (40): four samples around a point, averaged -- the same four places as "ds4" is given,
 *   one pixel out each way, with no weights of its own. It is asked for where a shadow is laid
 *   over what is behind it (the cards of the switcher of running applications) and in the home
 *   screen's edit mode. CoreAnimation's OpenGL ES renderer has no shader for it and, unlike the
 *   ones it never asks about, it asks and is told no -- and then what needs it is not drawn at
 *   all, so the shadow is missing. This waits for a way to hand CoreAnimation a program where it
 *   looks for one: answering that the renderer has the function (src/inject.c, glyes=40) only
 *   kills the window server, and no draw with no program ever arrives here (see there).
 */
static const char blur4_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform highp vec2 places[4];\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "out lowp vec4 result;\n"
    "void main() {\n"
    "  highp vec2 middle = texcoord / vec2(textureSize(texture0, 0));\n"
    "  result = .25 * (texture(texture0, middle + places[0]) + texture(texture0, middle + places[1]) +\n"
    "      texture(texture0, middle + places[2]) + texture(texture0, middle + places[3]));\n"
    "}\n";

static const char box_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform highp vec2 places[4];\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "out lowp vec4 result;\n"
    "void main() {\n"
    "  highp vec2 middle = texcoord / vec2(textureSize(texture0, 0));\n"
    "  highp vec4 sum = vec4(0.);\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    sum += texture(texture0, middle + places[i]) + texture(texture0, middle - places[i]);\n"
    "    sum += texture(texture0, middle + places[i] * vec2(1., -1.)) + texture(texture0, middle + places[i] * vec2(-1., 1.));\n"
    "  }\n"
    "  result = sum * .0625;\n"
    "}\n";

static int function_numbers;            /* boot-arg glnumbers=1 */

/* Four of a function's numbers at a time, for the line above (one of a few buffers in turn). */
static const char *
number_text(const float *values, size_t from, size_t count)
{
	static char texts[5][80];
	static unsigned which;
	char *text = texts[which++ % (sizeof(texts) / sizeof(texts[0]))];

	if (from >= count) {
		return "";
	}
	snprintf(text, sizeof(texts[0]), " [%g %g %g %g]", (double)values[from],
	    from + 1 < count ? (double)values[from + 1] : 0.0, from + 2 < count ? (double)values[from + 2] : 0.0,
	    from + 3 < count ? (double)values[from + 3] : 0.0);
	return text;
}

static void *ca_context;                /* CoreAnimation's GLContext */
static GLfloat function_values[90][20];
static uint8_t function_given[90];

/* From inject.c, at every GLContext::function_uniform(): the numbers a function is given, which no shader of CoreAnimation's takes. */
void
redwood_gl_function_values(void *context, unsigned function, unsigned index, size_t components, size_t count, const float *values)
{
	static uint8_t said[90];

	ca_context = context;
	if (function >= 90 || index != 0 || components * count > 20) {
		return;
	}
	/* (boot-arg glnumbers=1: every set of numbers a function is given that is not the one before,
	   up to a dozen of them -- the same function serves many a layer, with a matrix of its own) */
	if (!said[function] || (function_numbers && said[function] < 12 &&
	    memcmp(function_values[function], values, components * count * sizeof(values[0])) != 0)) {
		said[function]++;
		say("redwood-gl: CoreAnimation gives its function %u numbers: %zu of %zu:%s%s%s%s%s%s%s%s%s%s\n", function, count,
		    components, number_text(values, 0, components * count), number_text(values, 4, components * count),
		    number_text(values, 8, components * count), number_text(values, 12, components * count),
		    number_text(values, 16, components * count), "", "", "", "", "");
	}
	memcpy(function_values[function], values, components * count * sizeof(values[0]));
	function_given[function] = (uint8_t)(components * count);
}

/* boot-arg glplain=0: leave such draws as they are; 2: also those without a texture; 3: the two with a colour matrix drawn plainly too */
static int plain_draws = 1;

/*
 * The blur whose radius varies over the picture (the filter variableBlur with a mask: the strip
 * under the status bar in Search, through which what scrolls up fades into a blur) is made of two
 * functions, "vrd" (38) and "vrb" (39): the first, four times over, is to make of a picture its
 * smaller copies, each from the one before, and the second reads among them by the mask. In the
 * Metal renderer the copies are the levels of one texture. The OpenGL ES renderer has neither
 * shader, and nothing that says which level is drawn into: what it does, four times, is to clear
 * the texture and draw into it with that same texture as the source. What that leaves is the
 * driver's to decide (here now the picture, now nothing: the strip came out black after one
 * route to Search and right after another).
 * Here the levels are textures of our own, each half the size of the one before, one chain of
 * them for each picture blurred so: "vrd", whose one number is the level it reads, makes level
 * L + 1 of level L instead of drawing the picture into itself (vblur_level()), and "vrb" reads
 * the chain by the mask (vblur_draw_begin()). Boot-arg vblur=0 leaves it as it was before: no
 * level made, the picture not drawn from itself nor cleared for it, and "vrb" copying it out
 * plainly -- the strip unblurred. That stand-in had a fault of its own: it showed whatever the
 * picture last held, and once in a few dozen times in Search that was the wallpaper half dimmed
 * as it had been in the middle of Search's coming in, until something drew the strip again.
 *
 * Which function a draw is can be asked of CoreAnimation's context only while it draws (between
 * frames the place it is read from may be gone: the window server died of being asked at a
 * glClear). So every clear of a texture is put off, with the scissor and the colour it was to be
 * made with, until the next draw says what it is: that function, and the clear is dropped with
 * the draw; anything else, and it is made first (as it is before anything else that could tell
 * the difference: another framebuffer, another attachment, a texture deleted or filled, the end
 * of a frame). Only the clears of a texture that was also bound to be read used to be put off,
 * but CoreAnimation clears a surface as it makes it the target (GLESContext::set_surface: the
 * framebuffer, the viewport, the clear), before it binds the textures of the draw that follows:
 * the first of the four clears found the picture of the step before on the first unit, was
 * made, and left the strip black -- now in the first Search of a run, now from the second on,
 * by what had been drawn before.
 */
/*
 * Boot-arg vblur=0: the stand-in. vblur=2, for checking: the strip painted by its mask instead of
 * blurred, red where the radius is whole, blue where there is none, and the mask's pixels in the log.
 */
static int vblur_on = 1;

/*
 * Halving: a pixel of the level made is the average of the sixteen of the level it is made of
 * around it, by weight (four samples, each the GPU's own average of four pixels), which is what
 * makes a chain of such levels look blurred rather than coarse when it is read back enlarged.
 */
static const char vblur_vertex[] =
    "#version 300 es\n"
    "void main() {\n"
    "  vec2 corner = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
    "  gl_Position = vec4(corner, 0.0, 1.0);\n"
    "}\n";
static const char halve_fragment[] =
    "#version 300 es\n"
    "uniform highp sampler2D source;\n"
    "uniform highp vec2 texel;\n"
    "out highp vec4 result;\n"
    "void main() {\n"
    "  highp vec2 at = gl_FragCoord.xy * 2.0 * texel;\n"
    "  result = 0.25 * (texture(source, at + texel * vec2(-1.0, -1.0)) + texture(source, at + texel * vec2(1.0, -1.0)) +\n"
    "      texture(source, at + texel * vec2(-1.0, 1.0)) + texture(source, at + texel * vec2(1.0, 1.0)));\n"
    "}\n";
/*
 * Reading the chain: the mask (its opacity, on the second unit, at CoreAnimation's second texture
 * coordinates) says how much of the radius (the function's first number, in pixels of the
 * picture) is wanted at each pixel; a radius of r is read at level log2(r), between two levels
 * mixed. The mask's coordinates run past its ends (above the strip's top, below its bottom) and
 * the texture repeats: unheld, the last row of the strip read the mask's first, the whole radius,
 * and came out a line blurred darker than what it lay on. They are held to the mask's ends.
 * With the function's second number set (inputNormalizeEdges, it seems), what the blur drew in
 * from outside the picture -- nothing, transparent -- is made up for by dividing by the opacity,
 * as the edges of an ordinary blur are.
 * The colour's opacity is the blurring layer's (Spotlight's strip fades so while the gesture that
 * dismisses Search is under way), and CoreAnimation puts what this draws on the screen as it is,
 * without blending: so the opacity is how much of the blur is shown over the picture itself, not a
 * darkening. Multiplied in, the strip went dark with it -- to a quarter, in four frames, at each
 * start of that gesture -- and stayed dark whenever the gesture ended between two of the window
 * server's renderings of the strip: it reuses the last one until what is behind the strip changes
 * (the dark strip in Search, rc.jobs.strip).
 */
static const char vblur_draw_vertex[] =
    "#version 300 es\n"
    "uniform highp mat4 vertex_matrix;\n"
    "in highp vec4 vertex_position;\n"
    "in lowp vec4 vertex_color;\n"
    "in highp vec2 vertex_texcoord0;\n"
    "in highp vec2 vertex_texcoord1;\n"
    "out lowp vec4 color;\n"
    "out highp vec2 texcoord;\n"
    "out highp vec2 maskcoord;\n"
    "void main() {\n"
    "  gl_Position = vertex_matrix * vertex_position;\n"
    "  color = vertex_color;\n"
    "  texcoord = vertex_texcoord0;\n"
    "  maskcoord = vertex_texcoord1;\n"
    "}\n";
static const char vblur_fragment[] =
    "#version 300 es\n"
    "uniform highp sampler2D level0;\n"
    "uniform highp sampler2D mask;\n"
    "uniform highp sampler2D level1;\n"
    "uniform highp sampler2D level2;\n"
    "uniform highp sampler2D level3;\n"
    "uniform highp sampler2D level4;\n"
    "uniform highp float radius;\n"
    "uniform int levels;\n"
    "uniform highp float normalize_edges;\n"
    "uniform int paint;\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "in highp vec2 maskcoord;\n"
    "out highp vec4 result;\n"
    "highp vec4 level(int k, highp vec2 at) {\n"
    "  if (k <= 0) return texture(level0, at);\n"
    "  if (k == 1) return texture(level1, at);\n"
    "  if (k == 2) return texture(level2, at);\n"
    "  if (k == 3) return texture(level3, at);\n"
    "  return texture(level4, at);\n"
    "}\n"
    "void main() {\n"
    "  highp vec2 at = texcoord / vec2(textureSize(level0, 0));\n"
    "  highp vec2 mask_size = vec2(textureSize(mask, 0));\n"
    "  highp vec2 m_at = maskcoord.x > 1.5 || maskcoord.y > 1.5 ? maskcoord / mask_size : maskcoord;\n"
    "  m_at = clamp(m_at, 0.5 / mask_size, 1.0 - 0.5 / mask_size);\n"
    "  highp float m = texture(mask, m_at).a;\n"
    "  highp float lod = clamp(log2(max(m * radius, 1.0)), 0.0, float(levels - 1));\n"
    "  int k = int(floor(lod));\n"
    "  highp vec4 c = mix(level(k, at), level(min(k + 1, levels - 1), at), lod - float(k));\n"
    "  if (normalize_edges > 0.5) {\n"
    "    c = c.a > 0.004 ? vec4(c.rgb / c.a, 1.0) : vec4(0.0);\n"
    "    highp vec4 sharp = texture(level0, at);\n"
    "    sharp = sharp.a > 0.004 ? vec4(sharp.rgb / sharp.a, 1.0) : c;\n"
    "    result = vec4(mix(sharp.rgb, c.rgb, color.a), 1.0);\n"
    "  } else {\n"
    "    result = color * c;\n"
    "  }\n"
    "  if (paint != 0) {\n"
    "    highp float t = m;\n"
    "    result = vec4(t, 0.25 * c.g, 1.0 - t, 1.0);\n"
    "  }\n"
    "}\n";

static GLuint
vblur_program(const char *vertex, const char *fragment, const char *what)
{
	GLuint program = glCreateProgram(), shader;
	const GLchar *text;
	GLint good = 0;
	char said[512] = "";

	shader = glCreateShader(GL_VERTEX_SHADER);
	text = vertex;
	glShaderSource(shader, 1, &text, NULL);
	glCompileShader(shader);
	glAttachShader(program, shader);
	shader = glCreateShader(GL_FRAGMENT_SHADER);
	text = fragment;
	glShaderSource(shader, 1, &text, NULL);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
	if (!good) {
		glGetShaderInfoLog(shader, sizeof(said), NULL, said);
	}
	glAttachShader(program, shader);
	glBindAttribLocation(program, 0, "vertex_position");
	glBindAttribLocation(program, 1, "vertex_color");
	glBindAttribLocation(program, 2, "vertex_texcoord0");
	glBindAttribLocation(program, 3, "vertex_texcoord1");
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &good);
	say("redwood-gl: a program of ours for the blur whose radius varies (%s): %s %s\n", what, good ? "made" : "NOT MADE", said);
	return good ? program : 0;
}

static struct vblur_chain *
vblur_chain_of(struct eagl *e, GLuint picture, bool make)
{
	struct vblur_chain *oldest = &e->chains[0];

	for (unsigned i = 0; i < VBLUR_CHAINS; i++) {
		if (e->chains[i].picture == picture && picture != 0) {
			return &e->chains[i];
		}
		if (e->chains[i].used < oldest->used) {
			oldest = &e->chains[i];
		}
	}
	if (!make) {
		return NULL;
	}
	/* (the one least lately used gives its textures up; they are made again at the sizes wanted) */
	oldest->picture = picture;
	oldest->made = 0;
	oldest->width = oldest->height = 0;
	return oldest;
}

static void
vblur_forget(struct eagl *e, GLuint picture)
{
	struct vblur_chain *chain = vblur_chain_of(e, picture, false);

	if (chain != NULL) {
		chain->picture = 0;
		chain->made = 0;
	}
}

/*
 * A draw of "vrd" (function 38) that reads level `from`: level from + 1 is made of it, in a
 * texture of ours. Every bit of state touched is put back as CoreAnimation had it.
 */
static void
vblur_level(struct eagl *e, int from)
{
	GLuint picture = e->bound[0];
	struct vblur_chain *chain;
	GLint view[4], box[4], width = 0, height = 0, to = from + 1;
	GLboolean scissored, blended;
	GLuint source;

	if (from < 0 || to >= VBLUR_LEVELS || picture == 0) {
		return;
	}
	if (e->halve == 0) {
		e->halve = vblur_program(vblur_vertex, halve_fragment, "halving");
		if (e->halve != 0) {
			glUseProgram(e->halve);
			glUniform1i(glGetUniformLocation(e->halve, "source"), 0);
			e->halve_texel = glGetUniformLocation(e->halve, "texel");
			glUseProgram(0);
		}
	}
	if (e->halve == 0) {
		return;
	}
	glActiveTexture(GL_TEXTURE0);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
	chain = vblur_chain_of(e, picture, true);
	chain->used = e->frames + 1;
	if (chain->width != width || chain->height != height) {
		chain->width = width;
		chain->height = height;
		chain->made = 1;
		for (int k = 1; k < VBLUR_LEVELS; k++) {
			chain->level_width[k] = 0;
		}
	}
	if (from == 0) {
		chain->made = 1;                        /* (the picture is new: the levels made of the one before are not of it) */
	}
	if (from >= chain->made) {
		glActiveTexture(GL_TEXTURE0 + e->unit);
		return;                                 /* (the level it is to be made of is not there) */
	}
	if (chain->level_width[to] == 0) {
		GLsizei w = chain->width, h = chain->height;

		for (int k = 0; k < to; k++) {
			w = w / 2 > 1 ? w / 2 : 1;
			h = h / 2 > 1 ? h / 2 : 1;
		}
		if (chain->level[to] == 0) {
			glGenTextures(1, &chain->level[to]);
			glGenFramebuffers(1, &chain->framebuffer[to]);
		}
		glBindTexture(GL_TEXTURE_2D, chain->level[to]);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri(GL_TEXTURE_2D, 0x2801, 0x2601);         /* min filter: linear */
		glTexParameteri(GL_TEXTURE_2D, 0x2800, 0x2601);         /* mag filter: linear */
		glTexParameteri(GL_TEXTURE_2D, 0x2802, 0x812f);         /* clamp to edge */
		glTexParameteri(GL_TEXTURE_2D, 0x2803, 0x812f);
		glBindFramebuffer(GL_FRAMEBUFFER, chain->framebuffer[to]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, chain->level[to], 0);
		chain->level_width[to] = w;
		chain->level_height[to] = h;
	}
	source = from == 0 ? picture : chain->level[from];
	glGetIntegerv(GL_VIEWPORT, view);
	glGetIntegerv(GL_SCISSOR_BOX, box);
	scissored = glIsEnabled(GL_SCISSOR_TEST);
	blended = glIsEnabled(GL_BLEND);
	glBindFramebuffer(GL_FRAMEBUFFER, chain->framebuffer[to]);
	glViewport(0, 0, chain->level_width[to], chain->level_height[to]);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);
	glUseProgram(e->halve);
	glBindTexture(GL_TEXTURE_2D, source);
	glUniform2f(e->halve_texel, 1.0f / (float)(from == 0 ? chain->width : chain->level_width[from]),
	    1.0f / (float)(from == 0 ? chain->height : chain->level_height[from]));
	glDrawArrays(GL_TRIANGLES, 0, 3);
	chain->made = to + 1;
	/* back as it was */
	glBindTexture(GL_TEXTURE_2D, picture);
	glUseProgram(0);
	(blended ? glEnable : glDisable)(GL_BLEND);
	(scissored ? glEnable : glDisable)(GL_SCISSOR_TEST);
	glScissor(box[0], box[1], box[2], box[3]);
	glViewport(view[0], view[1], view[2], view[3]);
	glBindFramebuffer(GL_FRAMEBUFFER, e->framebuffer);
	glActiveTexture(GL_TEXTURE0 + e->unit);
}

static bool
reads_what_it_writes(struct eagl *e)
{
	return e->program == 0 && e->colour != 0 && e->colour == e->bound[0] && ca_context != NULL &&
	       *(*(uint8_t **)((char *)ca_context + 0x10) + 0x10) == FUNCTION_VARIABLE_DOWNSAMPLE;
}

static void
clear_now(struct eagl *e)
{
	GLint box[4] = { 0, 0, 0, 0 };
	GLfloat colour[4] = { 0, 0, 0, 0 };
	GLboolean boxed;

	if (e->unclear == 0) {
		return;
	}
	boxed = glIsEnabled(GL_SCISSOR_TEST);
	glGetIntegerv(GL_SCISSOR_BOX, box);
	glGetFloatv(GL_COLOR_CLEAR_VALUE, colour);
	(e->unclear_boxed ? glEnable : glDisable)(GL_SCISSOR_TEST);
	glScissor(e->unclear_box[0], e->unclear_box[1], e->unclear_box[2], e->unclear_box[3]);
	glClearColor(e->unclear_colour[0], e->unclear_colour[1], e->unclear_colour[2], e->unclear_colour[3]);
	glClear(e->unclear);
	e->unclear = 0;
	(boxed ? glEnable : glDisable)(GL_SCISSOR_TEST);
	glScissor(box[0], box[1], box[2], box[3]);
	glClearColor(colour[0], colour[1], colour[2], colour[3]);
}

/* One of our programs, made: CoreAnimation's own vertex arrays go in at the places it has them. */
static GLuint
plain_program(const char *fragment, const char *what)
{
	GLuint program = glCreateProgram(), shader;
	const GLchar *text;
	GLint good = 0;

	shader = glCreateShader(GL_VERTEX_SHADER);
	text = plain_vertex;
	glShaderSource(shader, 1, &text, NULL);
	glCompileShader(shader);
	glAttachShader(program, shader);
	shader = glCreateShader(GL_FRAGMENT_SHADER);
	text = fragment;
	glShaderSource(shader, 1, &text, NULL);
	glCompileShader(shader);
	glAttachShader(program, shader);
	glBindAttribLocation(program, 0, "vertex_position");
	glBindAttribLocation(program, 1, "vertex_color");
	glBindAttribLocation(program, 2, "vertex_texcoord0");
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &good);
	say("redwood-gl: a program of ours for the draws CoreAnimation makes with none (%s): %s\n", what, good ? "made" : "NOT MADE");
	return program;
}

/*
 * A census (boot-arg glcensus=1) of what CoreAnimation's OpenGL ES renderer has no shader for and
 * meets all the same: every draw it makes with no program, by function, and every time it asks
 * for a function and is told there is none (it then draws the thing another way, or not at
 * all). Written down: each case the first time it is met, with what it is made of -- where on
 * which framebuffer, the textures, the blending, the numbers CoreAnimation has for the function
 * (a filter's inputs) and how the draw is made here; every ten seconds, what there was of each
 * in those seconds (which is what tells the screens of a scenario apart); and with that the
 * count of each since the start.
 */
enum { CENSUS_NOT_DRAWN, CENSUS_PLAIN, CENSUS_TABLE, CENSUS_VIBRANT, CENSUS_MASKING, CENSUS_BOX, CENSUS_BLUR4, CENSUS_LEVEL,
       CENSUS_VBLUR, CENSUS_KINDS };
static const char *const census_kinds[CENSUS_KINDS] = {
	"NOT DRAWN (no program, and no texture, or nothing of ours to draw it with, or it would read what it writes)", "drawn as the picture it is given (colour times texture)",
	"drawn through a table (ours, for the home indicator)", "drawn with our program for a colour matrix over what is behind",
	"drawn with our program for a colour matrix over premultiplied pixels",
	"drawn with our program that makes a picture eight times smaller",
	"drawn with our program that averages four samples around a point (a shadow's blur)",
	"made into a level of ours, half the size of the one before (a blur whose radius varies)",
	"drawn with our program that reads the levels by the mask (a blur whose radius varies)",
};
static int census_on;
static int vcm_plain_on;              /* glvcmplain=1: a vibrant matrix with no numbers drawn as a picture (as before) */
static struct census {
	unsigned draws[CENSUS_KINDS], lately[CENSUS_KINDS];
	unsigned refused, refused_lately;
	uint8_t said;                   /* a bit for each kind met */
} census[90];
static uint64_t census_told;

static const char *
census_name(unsigned function)
{
	static const char names[] = REDWOOD_CA_FUNCTIONS;
	static char name[4];

	memcpy(name, function < 90 ? names + 4 * function : "?  ", 3);
	return name;
}

/* From inject.c: CoreAnimation asked whether the function it is about to use exists, and was told no. */
static uint16_t frame_refused[90], frame_noprog[90][CENSUS_KINDS];     /* (glframes=1) this frame's, by function */

void
redwood_gl_function_refused(unsigned function)
{
	if (frame_lines && function < 90) {
		frame_refused[function]++;
	}
	if (census_on && function < 90) {
		census[function].refused++;
		census[function].refused_lately++;
	}
}

static void
census_draw(struct eagl *e, unsigned function, unsigned kind)
{
	/* (fix24: here, so that the functions our own blur draws -- 38, 39 -- start a trace too) */
	if ((int)function == trace_function && --trace_function_after == 0) {
		trace_function_met = 1;
	}
	char textures[200] = "", numbers[200] = "";
	GLint source = 0, destination = 0, viewport[4] = { 0, 0, 0, 0 };
	float low[2] = { 0, 0 }, high[2] = { 0, 0 };
	size_t used = 0;

	if (frame_lines && function < 90) {
		frame_noprog[function][kind]++;
	}
	if (!census_on || function >= 90) {
		return;
	}
	census[function].draws[kind]++;
	census[function].lately[kind]++;
	if (census[function].said & (1u << kind)) {
		return;
	}
	census[function].said |= (uint8_t)(1u << kind);
	for (unsigned unit = 0; unit < 4; unit++) {
		GLint width = 0, height = 0, format = 0;

		if (e->bound[unit] == 0) {
			continue;
		}
		glActiveTexture(GL_TEXTURE0 + unit);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
		used += (size_t)snprintf(textures + used, sizeof(textures) - used, " [%u] %d x %d (%#x)", unit, width, height,
		    (unsigned)format);
	}
	glActiveTexture(GL_TEXTURE0 + e->unit);
	for (unsigned i = 0; i < 4 && e->arrays[0].pointer != NULL && e->arrays[0].type == GL_FLOAT && e->arrays[0].size >= 2; i++) {
		float place[2];

		memcpy(place, (const uint8_t *)e->arrays[0].pointer + i * (size_t)(e->arrays[0].stride ? e->arrays[0].stride :
		    4 * e->arrays[0].size), sizeof(place));
		for (unsigned c = 0; c < 2; c++) {
			low[c] = i == 0 || place[c] < low[c] ? place[c] : low[c];
			high[c] = i == 0 || place[c] > high[c] ? place[c] : high[c];
		}
	}
	used = 0;
	for (unsigned i = 0; i < function_given[function] && used < sizeof(numbers) - 16; i++) {
		used += (size_t)snprintf(numbers + used, sizeof(numbers) - used, " %.3g", (double)function_values[function][i]);
	}
	glGetIntegerv(GL_BLEND_SRC_RGB, &source);
	glGetIntegerv(GL_BLEND_DST_RGB, &destination);
	glGetIntegerv(GL_VIEWPORT, viewport);
	say("redwood-gl: census: function %u (\"%s\") with no program, %s: first at %g,%g to %g,%g of framebuffer %u (%d x %d); "
	    "textures%s; blending %s (%#x, %#x); its numbers:%s\n", function, census_name(function), census_kinds[kind], (double)low[0],
	    (double)low[1], (double)high[0], (double)high[1], e->framebuffer, viewport[2], viewport[3], textures[0] ? textures : " none",
	    glIsEnabled(GL_BLEND) ? "on" : "off", (unsigned)source, (unsigned)destination, numbers[0] ? numbers : " none");
}

/* Every ten seconds: what there was since the last time, and in all. */
/*
 * (glframes=1) after a frame's line, when it is not what the frame before had: the functions
 * CoreAnimation was refused in it, its draws with no program by function and kind (census_kinds[]),
 * and what was done with groups that hold a vibrant layer (group_draw_begin()).
 */
static void
frame_functions(struct eagl *e)
{
	static char said[600];
	char text[600] = "";
	size_t used = 0;

	for (unsigned f = 0; f < 90 && used < sizeof(text) - 40; f++) {
		if (frame_refused[f] != 0) {
			used += (size_t)snprintf(text + used, sizeof(text) - used, " refused %u %s x%u;", f, census_name(f), frame_refused[f]);
		}
		for (unsigned k = 0; k < CENSUS_KINDS; k++) {
			if (frame_noprog[f][k] != 0 && used < sizeof(text) - 40) {
				used += (size_t)snprintf(text + used, sizeof(text) - used, " %u %s kind %u x%u;", f, census_name(f), k,
				    frame_noprog[f][k]);
			}
		}
	}
	if (group_covered + group_laid + group_flattened != 0 && used < sizeof(text) - 60) {
		used += (size_t)snprintf(text + used, sizeof(text) - used, " groups: %u covered, %u laid, %u flattened;", group_covered,
		    group_laid, group_flattened);
	}
	group_covered = group_laid = group_flattened = 0;
	if (used != 0 && strcmp(text, said) != 0) {
		say("redwood-gl: f %u functions:%s\n", e->frames, text);
	}
	memcpy(said, text, used + 1);
	bzero(frame_refused, sizeof(frame_refused));
	bzero(frame_noprog, sizeof(frame_noprog));
}

static void
census_report(void)
{
	char lately[900] = "", all[900] = "";
	size_t used_lately = 0, used_all = 0;
	uint64_t now = now_us();

	if (!census_on || now - census_told < 10000000) {
		return;
	}
	census_told = now;
	for (unsigned f = 0; f < 90; f++) {
		struct census *c = &census[f];
		unsigned drawn = 0, drawn_lately = 0;

		for (unsigned k = 0; k < CENSUS_KINDS; k++) {
			drawn += c->draws[k];
			drawn_lately += c->lately[k];
			c->lately[k] = 0;
		}
		if ((drawn_lately != 0 || c->refused_lately != 0) && used_lately < sizeof(lately) - 40) {
			used_lately += (size_t)snprintf(lately + used_lately, sizeof(lately) - used_lately, " %u %s x%u", f, census_name(f),
			    drawn_lately);
			if (c->refused_lately != 0) {
				used_lately += (size_t)snprintf(lately + used_lately, sizeof(lately) - used_lately, " (refused x%u)", c->refused_lately);
			}
		}
		if ((drawn != 0 || c->refused != 0) && used_all < sizeof(all) - 60) {
			used_all += (size_t)snprintf(all + used_all, sizeof(all) - used_all, " %u %s x%u", f, census_name(f), drawn);
			if (c->draws[CENSUS_NOT_DRAWN] != 0) {
				used_all += (size_t)snprintf(all + used_all, sizeof(all) - used_all, " (x%u not drawn)", c->draws[CENSUS_NOT_DRAWN]);
			}
			if (c->refused != 0) {
				used_all += (size_t)snprintf(all + used_all, sizeof(all) - used_all, " (refused x%u)", c->refused);
			}
		}
		c->refused_lately = 0;
	}
	if (lately[0] != 0) {
		say("redwood-gl: census: in the last ten seconds:%s\n", lately);
		say("redwood-gl: census: since the start:%s\n", all);
	}
}

/* A draw of "vrb" (function 39) made with our program over the chain: true if it can be. */
static bool
vblur_draw_begin(struct eagl *e, struct vblur_chain *chain, GLint enabled[4])
{
	static const GLfloat identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	static unsigned told;
	int levels = chain->made < 5 ? chain->made : 5;

	if (e->vblur == 0) {
		e->vblur = vblur_program(vblur_draw_vertex, vblur_fragment, "reading the levels by the mask");
		if (e->vblur == 0) {
			vblur_on = 0;                   /* (better the stand-in than nothing) */
			return false;
		}
		glUseProgram(e->vblur);
		glUniform1i(glGetUniformLocation(e->vblur, "level0"), 0);
		glUniform1i(glGetUniformLocation(e->vblur, "mask"), 1);
		for (int k = 1; k < 5; k++) {
			char name[8] = "levelN";

			name[5] = (char)('0' + k);
			glUniform1i(glGetUniformLocation(e->vblur, name), k + 1);
		}
		e->vblur_matrix = glGetUniformLocation(e->vblur, "vertex_matrix");
		e->vblur_radius = glGetUniformLocation(e->vblur, "radius");
		e->vblur_levels = glGetUniformLocation(e->vblur, "levels");
		e->vblur_normalize = glGetUniformLocation(e->vblur, "normalize_edges");
		e->vblur_paint = glGetUniformLocation(e->vblur, "paint");
	}
	glUseProgram(e->vblur);
	glUniformMatrix4fv(e->vblur_matrix, 1, 0, e->matrix != NULL ? e->matrix : identity);
	glUniform1f(e->vblur_radius, function_values[FUNCTION_VARIABLE_BLUR][0]);
	glUniform1i(e->vblur_levels, levels);
	glUniform1f(e->vblur_normalize, function_values[FUNCTION_VARIABLE_BLUR][1]);
	glUniform1i(e->vblur_paint, vblur_on == 2);
	for (int k = 1; k < 5; k++) {
		glActiveTexture(GL_TEXTURE0 + k + 1);
		glBindTexture(GL_TEXTURE_2D, k < chain->made ? chain->level[k] : e->bound[0]);
	}
	glActiveTexture(GL_TEXTURE0 + e->unit);
	e->vblur_bound = true;
	for (GLuint i = 0; i < 4; i++) {
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
		if (!enabled[i]) {
			glEnableVertexAttribArray(i);
		}
	}
	if (told++ < 4) {
		const uint8_t *at = e->arrays[3].pointer;
		float first[2] = { 0, 0 };

		if (at != NULL && e->arrays[3].type == GL_FLOAT) {
			memcpy(first, at, sizeof(first));
		}
		say("redwood-gl: a blur whose radius varies, read by its mask: %d levels of texture %u (%d x %d), radius %g, numbers %g %g "
		    "%g; the mask's coordinates at the first corner %g %g\n", levels, chain->picture, chain->width, chain->height,
		    (double)function_values[FUNCTION_VARIABLE_BLUR][0], (double)function_values[FUNCTION_VARIABLE_BLUR][1],
		    (double)function_values[FUNCTION_VARIABLE_BLUR][2], (double)function_values[FUNCTION_VARIABLE_BLUR][3],
		    (double)first[0], (double)first[1]);
	}
	if (vblur_on == 2 && told <= 2) {
		/* the mask itself, for the log: a pixel in every twelve, blue green red opacity */
		uint8_t column[4 * 512];
		GLint height = 0;
		char said[1024];
		size_t used = 0;

		glActiveTexture(GL_TEXTURE0 + 1);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		glActiveTexture(GL_TEXTURE0 + e->unit);
		if (height > 0 && height <= 512) {
			if (e->reader == 0) {
				glGenFramebuffers(1, &e->reader);
			}
			glBindFramebuffer(GL_FRAMEBUFFER, e->reader);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e->bound[1], 0);
			glPixelStorei(GL_PACK_ALIGNMENT, 1);
			glReadPixels(0, 0, 1, height, GL_BGRA, GL_UNSIGNED_BYTE, column);
			glPixelStorei(GL_PACK_ALIGNMENT, 4);
			glBindFramebuffer(GL_FRAMEBUFFER, e->framebuffer);
			for (GLint y = 0; y < height && used < sizeof(said) - 32; y += 12) {
				used += (size_t)snprintf(said + used, sizeof(said) - used, " %d:%u,%u,%u,%u", y, column[4 * y], column[4 * y + 1],
				    column[4 * y + 2], column[4 * y + 3]);
			}
			say("redwood-gl: the mask of the blur whose radius varies (texture %u, 1 x %d), from its first row:%s (error %#x)\n",
			    e->bound[1], height, said, glGetError());
		}
	}
	return true;
}

/*
 * A vibrant layer inside a group. While a layer of Control Center fades in (its opacity below 1),
 * CoreAnimation draws it and what is in it into a picture of its own, a group, and lays that over
 * the screen at the layer's opacity; at 1 it draws them straight onto the screen. The round
 * buttons of the connectivity module and the "Not Playing" title are vibrant: function 45 ("vcm",
 * our program for a colour matrix over what is behind, which reads the picture it draws into),
 * and in a group what is behind them is the group's picture, cleared to nothing: the colour matrix
 * of nothing is nothing, and they were missing from the screen until the fade was over, the
 * buttons' discs and the title coming in at once some half a second after the rest.
 *
 * So a vibrant draw into a group that holds nothing yet keeps there what it covers (its layer's
 * opacity times its mask), and the matrix with it; when that group is laid over the screen (or
 * over another picture with something in it), our program puts the matrix over what is there
 * by that coverage times the group's opacity -- which is what the group would have given had it
 * been started from what is behind it, and what the draw at full opacity gives. A group that
 * holds a vibrant layer's coverage and is then drawn into, or read any other way, is first made
 * what it would have been (the colour matrix of nothing, by the coverage). A group laid into
 * another group that holds nothing yet passes its coverage on. Boot-arg glgroup=0: as before.
 */

static const char group_cover_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform highp vec4 texmat;\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "out lowp vec4 result;\n"
    "void main() {\n"
    "  result = color * texture(texture0, texcoord * texmat.xy + texmat.zw);\n"
    "}\n";
static const char group_over_fragment[] =
    "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "uniform lowp sampler2D texture0;\n"
    "uniform highp vec4 texmat;\n"
    "uniform mediump vec4 colours[5];\n"
    "in lowp vec4 color;\n"
    "in highp vec2 texcoord;\n"
    "layout(location = 0) inout highp vec4 result;\n"
    "void main() {\n"
    "  mediump vec4 layer = color * texture(texture0, texcoord * texmat.xy + texmat.zw);\n"
    "  mediump vec4 behind = result, s = behind;\n"
    "  s.rgb = s.rgb / max(s.a, .005);\n"
    "  s = s.r * colours[0] + s.g * colours[1] + s.b * colours[2] + s.a * colours[3] + colours[4];\n"
    "  s.a = clamp(s.a, 0., 1.);\n"
    "  s.rgb = clamp(s.rgb * s.a, 0., 1.);\n"
    "  result = mix(behind, s, layer.a);\n"
    "}\n";
static const char group_flat_fragment[] =
    "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "uniform mediump vec4 flat_colour;\n"
    "layout(location = 0) inout highp vec4 result;\n"
    "void main() {\n"
    "  result = flat_colour * result.a;\n"
    "}\n";

#ifndef GL_BLEND_SRC_ALPHA
#define GL_BLEND_SRC_ALPHA              0x80cb
#define GL_BLEND_DST_ALPHA              0x80ca
#endif
#define GL_ONE                          1
#define GL_ONE_MINUS_SRC_ALPHA          0x0303

static GLfloat
clamp01(GLfloat value)
{
	return value < 0 ? 0 : value > 1 ? 1 : value;
}

/* The state of a texture of CoreAnimation's own (not one that stands for an IOSurface), or NULL. */
static struct group_texture *
group_of(struct eagl *e, GLuint texture)
{
	if (!group_vibrant_on || texture == 0 || texture >= GROUP_TEXTURES || image_of(e, texture) != NULL) {
		return NULL;
	}
	if (e->groups == NULL && (e->groups = calloc(GROUP_TEXTURES, sizeof(*e->groups))) == NULL) {
		return NULL;
	}
	return &e->groups[texture];
}

/* Our programs for it, made the first time. */
static bool
group_programs(struct eagl *e)
{
	GLint good = 0, good2 = 0, good3 = 0;

	if (e->group_cover != 0 || e->group_failed) {
		return !e->group_failed;
	}
	e->group_cover = plain_program(group_cover_fragment, "a vibrant layer's coverage, in a group");
	e->group_over = plain_program(group_over_fragment, "a group's vibrant layer over what is behind it");
	e->group_flat = plain_program(group_flat_fragment, "a group's vibrant layer as it would have been");
	glGetProgramiv(e->group_cover, GL_LINK_STATUS, &good);
	glGetProgramiv(e->group_over, GL_LINK_STATUS, &good2);
	glGetProgramiv(e->group_flat, GL_LINK_STATUS, &good3);
	e->group_failed = !good || !good2 || !good3;
	e->group_cover_matrix = glGetUniformLocation(e->group_cover, "vertex_matrix");
	e->group_cover_texmat = glGetUniformLocation(e->group_cover, "texmat");
	e->group_over_matrix = glGetUniformLocation(e->group_over, "vertex_matrix");
	e->group_over_texmat = glGetUniformLocation(e->group_over, "texmat");
	e->group_over_colours = glGetUniformLocation(e->group_over, "colours");
	e->group_flat_matrix = glGetUniformLocation(e->group_flat, "vertex_matrix");
	e->group_flat_colour = glGetUniformLocation(e->group_flat, "flat_colour");
	return !e->group_failed;
}

/*
 * A group that holds a vibrant layer's coverage made what CoreAnimation drew into it: the colour
 * matrix of nothing (its numbers added, opacity and all), by the coverage. Drawn through a
 * framebuffer of ours, the whole texture; everything of CoreAnimation's put back after.
 */
static void
group_flatten(struct eagl *e, GLuint texture, struct group_texture *g)
{
	static const GLfloat identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	static const GLfloat corners[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	GLint view[4], box[4], width = 0, height = 0, enabled[3];
	GLboolean scissored, blending;
	GLfloat flat[4], alpha = clamp01(g->colours[19]);

	g->state = GROUP_NONE;
	group_flattened++;
	flat[3] = alpha;
	for (int i = 0; i < 3; i++) {
		flat[i] = clamp01(g->colours[16 + i] * alpha);
	}
	glGetIntegerv(GL_VIEWPORT, view);
	glGetIntegerv(GL_SCISSOR_BOX, box);
	scissored = glIsEnabled(GL_SCISSOR_TEST);
	blending = glIsEnabled(GL_BLEND);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, texture);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
	glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
	glBindTexture(GL_TEXTURE_2D, e->bound[0]);
	glActiveTexture(GL_TEXTURE0 + e->unit);
	if (e->reader == 0) {
		glGenFramebuffers(1, &e->reader);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, e->reader);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	glViewport(0, 0, width, height);
	glDisable(GL_SCISSOR_TEST);
	if (flat[3] == 0) {
		GLfloat colour[4];

		/* (nothing by any coverage is nothing: the numbers add no opacity, as they do not in Control Center) */
		glGetFloatv(GL_COLOR_CLEAR_VALUE, colour);
		glClearColor(0, 0, 0, 0);
		glClear(GL_COLOR_BUFFER_BIT);
		glClearColor(colour[0], colour[1], colour[2], colour[3]);
	} else if (group_programs(e)) {
		glDisable(GL_BLEND);
		glUseProgram(e->group_flat);
		glUniformMatrix4fv(e->group_flat_matrix, 1, 0, identity);
		glUniform4fv(e->group_flat_colour, 1, flat);
		for (GLuint i = 0; i < 3; i++) {
			glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
		}
		glDisableVertexAttribArray(1);
		glDisableVertexAttribArray(2);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, corners);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glVertexAttribPointer(0, e->arrays[0].size, e->arrays[0].type, 0, e->arrays[0].stride, e->arrays[0].pointer);
		for (GLuint i = 0; i < 3; i++) {
			(enabled[i] ? glEnableVertexAttribArray : glDisableVertexAttribArray)(i);
		}
		glUseProgram(e->program);
		(blending ? glEnable : glDisable)(GL_BLEND);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, e->framebuffer);
	glViewport(view[0], view[1], view[2], view[3]);
	glScissor(box[0], box[1], box[2], box[3]);
	(scissored ? glEnable : glDisable)(GL_SCISSOR_TEST);
}

/* A texture's contents are made anew (an upload, a copy into it): whatever it held is gone. */
static void
group_forget(struct eagl *e, GLuint texture)
{
	struct group_texture *g = e->groups != NULL && texture < GROUP_TEXTURES ? &e->groups[texture] : NULL;

	if (g != NULL) {
		g->state = GROUP_NONE;
	}
}

/* A texture is about to be read other than by a draw that lays a group over a picture: it is made what it would have been. */
static void
group_read(struct eagl *e, GLuint texture)
{
	struct group_texture *g = e->groups != NULL && texture != 0 && texture < GROUP_TEXTURES ? &e->groups[texture] : NULL;

	if (g != NULL && g->state == GROUP_VIBRANT) {
		group_flatten(e, texture, g);
	}
}

/* CoreAnimation's own uniform of its program in use, by name (a matrix of 16 numbers, or a vector of 4); false if it has none. */
static bool
group_uniform(struct eagl *e, const char *name, GLfloat *values)
{
	GLint location = glGetUniformLocation(e->program, name);

	if (location < 0) {
		return false;
	}
	glGetUniformfv(e->program, location, values);
	return true;
}

/*
 * Before a draw: is it one of the above, and if so, set up for it (the draw itself is CoreAnimation's,
 * with its arrays). Returns 0 for a draw left as it is, 1 for one of ours (group_draw_end() after it).
 */
static int
group_draw_begin(struct eagl *e, GLint enabled[4])
{
	static const GLfloat identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	static uint8_t said[90];
	unsigned function = ca_context != NULL ? *(*(uint8_t **)((char *)ca_context + 0x10) + 0x10) : 90;
	struct group_texture *into = group_of(e, e->colour), *from = NULL;
	const GLfloat *colours = NULL;
	GLfloat matrix[16], texmat[4] = { 1, 1, 0, 0 };
	bool cover;

	if (!group_vibrant_on || e->colour == 0 || e->framebuffer == 0) {
		return 0;
	}
	if (e->program == 0 && function == FUNCTION_VIBRANT_MATRIX && fetch_offered && function_given[function] == 20 &&
	    e->bound[0] != 0 && e->bound[0] != e->colour && into != NULL && (into->state == GROUP_FRESH ||
	    (into->state == GROUP_VIBRANT && memcmp(into->colours, function_values[function], sizeof(into->colours)) == 0))) {
		/* a vibrant layer drawn into a group with nothing in it: its coverage */
		GLint width = 1, height = 1;

		glActiveTexture(GL_TEXTURE0);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
		glActiveTexture(GL_TEXTURE0 + e->unit);
		texmat[0] = 1.f / (GLfloat)(width > 0 ? width : 1);
		texmat[1] = 1.f / (GLfloat)(height > 0 ? height : 1);
		memcpy(matrix, e->matrix != NULL ? e->matrix : identity, sizeof(matrix));
		colours = function_values[function];
		cover = true;
	} else if (e->program != 0 && e->bound[0] != 0 && e->bound[0] != e->colour && (from = group_of(e, e->bound[0])) != NULL &&
	    from->state == GROUP_VIBRANT) {
		/* a group that holds a vibrant layer laid over something */
		bool laid = function == 1 || function == 3;    /* ("img", "cim": the picture as it is, by the colour) */

		if (function < 90 && !said[function]) {
			said[function] = 1;
			say("redwood-gl: a group that holds a vibrant layer is drawn with CoreAnimation's function %u (\"%s\"): %s\n",
			    function, census_name(function), laid ? "the layer over what is behind it" : "made what it would have been");
		}
		if (!laid || !group_uniform(e, "vertex_matrix", matrix)) {
			group_flatten(e, e->bound[0], from);
			from = NULL;
		} else {
			if (!group_uniform(e, "texmat0", texmat)) {
				texmat[0] = texmat[1] = 1;
			}
			colours = from->colours;
			cover = into != NULL && (into->state == GROUP_FRESH ||
			    (into->state == GROUP_VIBRANT && memcmp(into->colours, colours, sizeof(into->colours)) == 0));
		}
	}
	if (colours == NULL || !group_programs(e)) {
		/* not one of ours: what it reads is what CoreAnimation drew, and what it draws into is no longer a
		 * vibrant layer's coverage, nor empty */
		for (unsigned unit = 0; unit < 4 && e->groups != NULL; unit++) {
			group_read(e, e->bound[unit]);
		}
		if (into != NULL) {
			if (into->state == GROUP_VIBRANT) {
				group_flatten(e, e->colour, into);
			}
			into->state = GROUP_NONE;
		}
		return 0;
	}
	clear_now(e);
	if (cover) {
		glUseProgram(e->group_cover);
		glUniformMatrix4fv(e->group_cover_matrix, 1, 0, matrix);
		glUniform4fv(e->group_cover_texmat, 1, texmat);
		e->group_blend = glIsEnabled(GL_BLEND);
		glGetIntegerv(GL_BLEND_SRC_RGB, &e->group_blend_func[0]);
		glGetIntegerv(GL_BLEND_DST_RGB, &e->group_blend_func[1]);
		glGetIntegerv(GL_BLEND_SRC_ALPHA, &e->group_blend_func[2]);
		glGetIntegerv(GL_BLEND_DST_ALPHA, &e->group_blend_func[3]);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
		if (into->state != GROUP_VIBRANT) {
			memcpy(into->colours, colours, sizeof(into->colours));
		}
		into->state = GROUP_VIBRANT;
		group_covered++;
	} else {
		glUseProgram(e->group_over);
		glUniformMatrix4fv(e->group_over_matrix, 1, 0, matrix);
		glUniform4fv(e->group_over_texmat, 1, texmat);
		glUniform4fv(e->group_over_colours, 5, colours);
		e->group_blend = glIsEnabled(GL_BLEND);
		glGetIntegerv(GL_BLEND_SRC_RGB, &e->group_blend_func[0]);
		glGetIntegerv(GL_BLEND_DST_RGB, &e->group_blend_func[1]);
		glGetIntegerv(GL_BLEND_SRC_ALPHA, &e->group_blend_func[2]);
		glGetIntegerv(GL_BLEND_DST_ALPHA, &e->group_blend_func[3]);
		glDisable(GL_BLEND);            /* (the program blends) */
		if (into != NULL) {
			if (into->state == GROUP_VIBRANT) {
				group_flatten(e, e->colour, into);
			}
			into->state = GROUP_NONE;
		}
		group_laid++;
	}
	for (GLuint i = 0; i < 3; i++) {
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
		if (!enabled[i]) {
			glEnableVertexAttribArray(i);
		}
	}
	return 1;
}

static void
group_draw_end(struct eagl *e, const GLint enabled[4])
{
	for (GLuint i = 0; i < 3; i++) {
		if (!enabled[i]) {
			glDisableVertexAttribArray(i);
		}
	}
	(e->group_blend ? glEnable : glDisable)(GL_BLEND);
	glBlendFuncSeparate((GLenum)e->group_blend_func[0], (GLenum)e->group_blend_func[1], (GLenum)e->group_blend_func[2],
	    (GLenum)e->group_blend_func[3]);
	glUseProgram(e->program);
}

static bool
plain_draw_begin(struct eagl *e, GLint enabled[4])
{
	static const GLfloat identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
	static uint8_t said[90];
	unsigned function = ca_context != NULL ? *(*(uint8_t **)((char *)ca_context + 0x10) + 0x10) : 90;      /* (90: not known yet) */
	GLint rows = 0;
	GLuint program;

	if (e->program == 0) {
		e->line.vrd += function == FUNCTION_VARIABLE_DOWNSAMPLE;
		e->line.vrb += function == FUNCTION_VARIABLE_BLUR;
	}

	if (e->unclear != 0 && reads_what_it_writes(e)) {
		e->unclear = 0;
	}
	clear_now(e);
	if (e->program != 0) {
		return false;
	}
	if (vblur_on && reads_what_it_writes(e) && function_given[FUNCTION_VARIABLE_DOWNSAMPLE] != 0) {
		static unsigned told;

		vblur_level(e, (int)function_values[FUNCTION_VARIABLE_DOWNSAMPLE][0]);
		census_draw(e, function, CENSUS_LEVEL);
		if (told++ < 8) {
			say("redwood-gl: a blur whose radius varies: level %d of texture %u made of level %d\n",
			    (int)function_values[FUNCTION_VARIABLE_DOWNSAMPLE][0] + 1, e->bound[0],
			    (int)function_values[FUNCTION_VARIABLE_DOWNSAMPLE][0]);
		}
		return false;
	}
	/*
	 * Nor is any other draw with no program that would read the very texture it draws into. The
	 * window server's snapshots end with one: function 61 ("edr", by its numbers the display's
	 * headroom, infinite: nothing to change) over the whole picture, with that picture as its
	 * texture. Drawn as the picture it is given, it read what the GPU had not yet written out of
	 * its own memory -- nothing -- and wrote that over everything: every launch image SpringBoard
	 * keeps came out black, and with it the zoom that opens an application the first time.
	 */
	if (!plain_draws || (plain_draws == 1 && e->bound[0] == 0) || reads_what_it_writes(e) ||
	    (e->colour != 0 && e->colour == e->bound[0])) {
		census_draw(e, function, CENSUS_NOT_DRAWN);
		return false;
	}
	if (function < 90 && !said[function]) {
		said[function] = 1;
		say("redwood-gl: a draw with no program is CoreAnimation's function %u (\"%s\")\n", function, census_name(function));
	}
	e->blended = 0;
	if (e->bound[0] != 0 && plain_draws != 3 && function < 90 && ((function == FUNCTION_VIBRANT_MATRIX && fetch_offered) ||
	    function == FUNCTION_MATRIX_PREMULTIPLIED) && function_given[function] == 20) {
		bool vibrant = function == FUNCTION_VIBRANT_MATRIX;

		if (vibrant && e->vibrant == 0) {
			GLint good = 0;

			e->vibrant = plain_program(vibrant_fragment, "a colour matrix over what is behind");
			glGetProgramiv(e->vibrant, GL_LINK_STATUS, &good);
			e->no_vibrant = !good;                  /* (a library without the extension: Mesa's software one) */
			e->vibrant_matrix = glGetUniformLocation(e->vibrant, "vertex_matrix");
			e->vibrant_colours = glGetUniformLocation(e->vibrant, "colours");
		} else if (!vibrant && e->masking == 0) {
			e->masking = plain_program(masking_fragment, "a colour matrix over premultiplied pixels");
			e->masking_matrix = glGetUniformLocation(e->masking, "vertex_matrix");
			e->masking_colours = glGetUniformLocation(e->masking, "colours");
		}
		if (vibrant && e->no_vibrant) {
			census_draw(e, function, CENSUS_NOT_DRAWN);     /* better nothing than the mask as a picture */
			return false;
		}
		census_draw(e, function, vibrant ? CENSUS_VIBRANT : CENSUS_MASKING);
		program = vibrant ? e->vibrant : e->masking;
		glUseProgram(program);
		glUniformMatrix4fv(vibrant ? e->vibrant_matrix : e->masking_matrix, 1, 0, e->matrix != NULL ? e->matrix : identity);
		glUniform4fv(vibrant ? e->vibrant_colours : e->masking_colours, 5, function_values[function]);
		if (vibrant && glIsEnabled(GL_BLEND)) {
			e->blended = 1;                 /* the program has blended already */
			glDisable(GL_BLEND);
		}
		for (GLuint i = 0; i < 3; i++) {
			glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
			if (!enabled[i]) {
				glEnableVertexAttribArray(i);
			}
		}
		return true;
	}
	if (vblur_on && e->bound[0] != 0 && e->bound[1] != 0 && function == FUNCTION_VARIABLE_BLUR && function_given[function] >= 2) {
		struct vblur_chain *chain = vblur_chain_of(e, e->bound[0], false);

		if (chain != NULL && chain->made > 0 && vblur_draw_begin(e, chain, enabled)) {
			census_draw(e, function, CENSUS_VBLUR);
			return true;
		}
	}
	if (e->bound[0] != 0 && plain_draws != 3 && function == FUNCTION_SHADOW_BLUR && function_given[function] == 8) {
		if (e->blur4 == 0) {
			e->blur4 = plain_program(blur4_fragment, "four samples around a point");
			e->blur4_matrix = glGetUniformLocation(e->blur4, "vertex_matrix");
			e->blur4_places = glGetUniformLocation(e->blur4, "places");
		}
		census_draw(e, function, CENSUS_BLUR4);
		glUseProgram(e->blur4);
		glUniformMatrix4fv(e->blur4_matrix, 1, 0, e->matrix != NULL ? e->matrix : identity);
		glUniform2fv(e->blur4_places, 4, function_values[function]);
		for (GLuint i = 0; i < 3; i++) {
			glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
			if (!enabled[i]) {
				glEnableVertexAttribArray(i);
			}
		}
		return true;
	}
	if (e->bound[0] != 0 && plain_draws != 3 && function == FUNCTION_DOWNSAMPLE_8 && function_given[function] == 8) {
		if (e->box == 0) {
			e->box = plain_program(box_fragment, "eight times smaller, sixteen samples");
			e->box_matrix = glGetUniformLocation(e->box, "vertex_matrix");
			e->box_places = glGetUniformLocation(e->box, "places");
		}
		census_draw(e, function, CENSUS_BOX);
		glUseProgram(e->box);
		glUniformMatrix4fv(e->box_matrix, 1, 0, e->matrix != NULL ? e->matrix : identity);
		glUniform2fv(e->box_places, 4, function_values[function]);
		for (GLuint i = 0; i < 3; i++) {
			glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
			if (!enabled[i]) {
				glEnableVertexAttribArray(i);
			}
		}
		return true;
	}
	if (function == FUNCTION_VIBRANT_MATRIX && !vcm_plain_on) {
		/*
		 * ios-sweet (2026-11-27): a vibrant colour matrix without its 20 numbers (or without what it needs) used to
		 * fall through to the plain program below, i.e. its mask drawn as a picture: the translucent red rectangle
		 * over the lock screen's clock, now and then (the Galaxy S7 port's "red veil" was the same draw, vcm as an
		 * image). Better nothing than the mask as a picture, as for a library without framebuffer fetch above.
		 * glvcmplain=1 draws it as before.
		 */
		static unsigned skipped;

		if (skipped++ < 8) {
			say("redwood-gl: vibrant colour matrix (function 45) with %u numbers%s: not drawn as a picture\n",
			    (unsigned)function_given[function], fetch_offered ? "" : " (no framebuffer fetch)");
		}
		census_draw(e, function, CENSUS_NOT_DRAWN);
		return false;
	}
	if (e->bound[0] != 0 && e->bound[1] != 0) {
		glActiveTexture(GL_TEXTURE0 + 1);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &rows);
		glActiveTexture(GL_TEXTURE0 + e->unit);
	}
	if (rows == 1) {
		if (e->lookup == 0) {
			e->lookup = plain_program(table_fragment, "through a table");
			e->lookup_matrix = glGetUniformLocation(e->lookup, "vertex_matrix");
			glUseProgram(e->lookup);
			glUniform1i(glGetUniformLocation(e->lookup, "table"), 1);
		}
		program = e->lookup;
	} else {
		if (e->plain == 0) {
			e->plain = plain_program(plain_fragment, "as they are");
			e->plain_matrix = glGetUniformLocation(e->plain, "vertex_matrix");
			e->plain_textured = glGetUniformLocation(e->plain, "textured");
		}
		program = e->plain;
	}
	census_draw(e, function, rows == 1 ? CENSUS_TABLE : CENSUS_PLAIN);
	glUseProgram(program);
	glUniformMatrix4fv(program == e->plain ? e->plain_matrix : e->lookup_matrix, 1, 0, e->matrix != NULL ? e->matrix : identity);
	if (program == e->plain) {
		glUniform1f(e->plain_textured, e->bound[0] != 0 ? 1 : 0);
	}
	for (GLuint i = 0; i < 3; i++) {
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled[i]);
		if (!enabled[i]) {
			glEnableVertexAttribArray(i);
		}
	}
	if (eagl_tracing || e->plain_said < 4) {
		const GLfloat *position = e->arrays[0].pointer, *where = e->arrays[2].pointer;

		e->plain_said++;
		say("redwood-gl: a draw with no program, into framebuffer %u: texture %u on the first unit%s; arrays %d %d %d; first "
		    "corner %g %g, texture coordinates %g %g\n", e->framebuffer, e->bound[0], rows == 1 ? ", a table on the second" : "",
		    enabled[0], enabled[1], enabled[2], position ? (double)position[0] : 0, position ? (double)position[1] : 0,
		    where ? (double)where[0] : 0, where ? (double)where[1] : 0);
	}
	return true;
}

static void
plain_draw_end(struct eagl *e, const GLint enabled[4])
{
	for (GLuint i = 0; i < 4; i++) {
		if (!enabled[i]) {
			glDisableVertexAttribArray(i);
		}
	}
	if (e->vblur_bound) {
		/* the textures of units 2 to 5 back as CoreAnimation had them */
		for (unsigned k = 2; k < 6; k++) {
			glActiveTexture(GL_TEXTURE0 + k);
			glBindTexture(GL_TEXTURE_2D, e->bound[k]);
		}
		glActiveTexture(GL_TEXTURE0 + e->unit);
		e->vblur_bound = false;
	}
	glUseProgram(0);
	if (e->blended) {
		glEnable(GL_BLEND);
		e->blended = 0;
	}
}

static void
my_glUseProgram(void *context, GLuint program)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x12c8);
	if (eagl_tracing) {
		eagl_trace("glUseProgram(%u)\n", program);
	}
	e->program = program;
	glUseProgram(program);
	EAGL_LEAVE(e, 0x12c8);
}

static void
my_glActiveTexture(void *context, GLenum unit)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0xab8);
	if (eagl_tracing) {
		eagl_trace("glActiveTexture(%#x)\n", unit);
	}
	e->unit = unit - 0x84c0;
	glActiveTexture(unit);
	EAGL_LEAVE(e, 0xab8);
}

static void
my_glUniformMatrix4fv(void *context, GLint location, GLsizei count, GLboolean transpose, const GLfloat *value)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1368);
	if (eagl_tracing) {
		eagl_trace("glUniformMatrix4fv(%d, %d, %d, %p)\n", location, count, transpose, (const void *)value);
		eagl_trace_floats(value, 16);
	}
	e->matrix = value;
	glUniformMatrix4fv(location, count, transpose, value);
	EAGL_LEAVE(e, 0x1368);
}

static void
my_glVertexAttribPointer(void *context, GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
    const void *pointer)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1000);
	if (eagl_tracing) {
		eagl_trace("glVertexAttribPointer(%u, %d, %#x, %d, %d, %p)\n", index, size, type, normalized, stride, pointer);
	}
	if (index < 8) {
		e->arrays[index].pointer = pointer;
		e->arrays[index].stride = stride;
		e->arrays[index].size = size;
		e->arrays[index].type = type;
	}
	glVertexAttribPointer(index, size, type, normalized, stride, pointer);
	EAGL_LEAVE(e, 0x1000);
}


/*
 * fix20: CoreAnimation starts a frame of the display by drawing the whole of it in one colour (in fix9's trace, three
 * such draws into the display's picture, black, blending off, then the wallpaper over them). On a tiling GPU a draw
 * like that is a full-screen pass of fragments, and a pass that does not begin with a clear also has every tile
 * loaded from memory first; a clear costs neither. So a draw with CoreAnimation's plainest program (its fragment
 * shader is only "gl_FragData[0] = color;"), one colour at every corner, covering exactly the viewport, with no
 * blending, depth, stencil or masked colour, into a surface of the display's or one CoreAnimation draws into, is made
 * a glClear of that colour (scissored to the viewport). glsolid=0: drawn as before.
 */
#define GL_SHADER_TYPE                  0x8b4f
#define GL_DEPTH_TEST_ON                0x0b71
#define GL_STENCIL_TEST_ON              0x0b90
#define GL_COLOR_WRITEMASK_Q            0x0c23
#define SOLID_PROGRAMS                  65536
static uint8_t solid_program[SOLID_PROGRAMS / 8];
static uint8_t span_program[SOLID_PROGRAMS / 8];  /* fix39: CoreAnimation's span programs (solid_note_program) */
static int solid_on = 1;

static void
solid_note_program(GLuint program)
{
	GLuint shaders[4];
	GLsizei n = 0;

	if (program >= SOLID_PROGRAMS) {
		return;
	}
	solid_program[program >> 3] &= (uint8_t)~(1u << (program & 7));
	span_program[program >> 3] &= (uint8_t)~(1u << (program & 7));
	glGetAttachedShaders(program, 4, &n, shaders);
	/*
	 * fix39: also whether this is CoreAnimation's program for its spans (the battery ring, the charging symbol, glyphs
	 * drawn row by row): a vertex shader that hands the vertex colour on as it is, and a fragment shader that writes it
	 * premultiplied -- what the span mask (span_mask()) works out on the processor, pixel for pixel.
	 */
	bool colour_as_given = false, premultiplied = false;

	for (GLsizei i = 0; i < n; i++) {
		GLint type = 0, length = 0;
		char *source;

		glGetShaderiv(shaders[i], GL_SHADER_TYPE, &type);
		if (type != GL_FRAGMENT_SHADER) {
			if (type == GL_VERTEX_SHADER) {
				glGetShaderiv(shaders[i], 0x8b88 /* GL_SHADER_SOURCE_LENGTH */, &length);
				if (length > 0 && length <= 65536 && (source = malloc((size_t)length + 1)) != NULL) {
					const char *at;

					glGetShaderSource(shaders[i], length + 1, NULL, source);
					at = strstr(source, "color =");
					colour_as_given = at != NULL && strncmp(at, "color = vertex_color;\n", 22) == 0 &&
					    strstr(at + 7, "color =") == NULL;
					free(source);
				}
			}
			continue;
		}
		glGetShaderiv(shaders[i], 0x8b88 /* GL_SHADER_SOURCE_LENGTH */, &length);
		if (length <= 0 || length > 65536 || (source = malloc((size_t)length + 1)) == NULL) {
			continue;
		}
		glGetShaderSource(shaders[i], length + 1, NULL, source);
		/*
		 * (fix22) the body of CoreAnimation's main and nothing else: the source as linked also has declarations
		 * common to every program (samplers among them) and our wrapper after it (fix21's log: programs 3, 50, 70)
		 */
		const char *body = strstr(source, "void main(void) {");
		bool plain = body != NULL && strncmp(body, "void main(void) {\n  gl_FragData[0] = color;\n}", 45) == 0;
		static unsigned told;

		if (plain) {
			solid_program[program >> 3] |= (uint8_t)(1u << (program & 7));
		}
		premultiplied = premultiplied || (body != NULL &&
		    strncmp(body, "void main(void) {\n  gl_FragData[0] = vec4(color.rgb * color.a, color.a);\n}", 74) == 0);
		if (told++ < 80) {
			const char *main_at = strstr(source, "void main");
			char line[200];

			snprintf(line, sizeof(line), "%s", main_at != NULL ? main_at : "(no main)");
			for (char *c = line; *c != 0; c++) {
				if (*c == '\n') {
					*c = ' ';
				}
			}
			say("redwood-gl: program %u: %s; %s\n", program, plain ? "ONE COLOUR" : "other", line);
		}
		free(source);
	}
	if (colour_as_given && premultiplied) {
		span_program[program >> 3] |= (uint8_t)(1u << (program & 7));
		say("redwood-gl: fix39: program %u draws CoreAnimation's spans: they go as one mask a draw\n", program);
	}
}

static bool
solid_clear(struct eagl *e, GLenum mode, GLenum type, const void *indices, GLint first, GLsizei count)
{
	GLint view[4], enabled = 0;
	GLboolean mask[4];
	float low[2] = { 1e9f, 1e9f }, high[2] = { -1e9f, -1e9f }, colour[4] = { 0, 0, 0, 0 };
	const GLfloat *m = e->matrix;

	static unsigned told;
	const char *why = NULL;

	if (!solid_on || !((mode == GL_TRIANGLES && count == 6) || (mode == GL_TRIANGLE_STRIP && count == 4))) {
		return false;
	}
	if (e->program >= SOLID_PROGRAMS || !(solid_program[e->program >> 3] & (1u << (e->program & 7)))) {
		why = "program";
	} else if (m == NULL) {
		why = "no matrix";
	} else if (e->framebuffer == 0 || e->colour == 0 || image_of(e, e->colour) == NULL) {
		why = "not into a surface";
	} else if (e->arrays[0].pointer == NULL || e->arrays[0].type != GL_FLOAT || e->arrays[0].size < 2) {
		why = "positions";
	} else if (e->arrays[1].pointer == NULL || e->arrays[1].type != GL_HALF_FLOAT || e->arrays[1].size != 4) {
		why = "colours";
	} else if (glIsEnabled(GL_BLEND)) {
		why = "blending";
	} else if (glIsEnabled(GL_DEPTH_TEST_ON) || glIsEnabled(GL_STENCIL_TEST_ON)) {
		why = "depth/stencil";
	}
	if (why != NULL) {
		/* (fix21: the ones that look like a full-screen fill, for the log: a first vertex at 0,0 and no blending) */
		if (told < 40 && why[0] != 'b' && e->arrays[0].pointer != NULL && e->arrays[0].type == GL_FLOAT &&
		    indices == NULL && !glIsEnabled(GL_BLEND)) {
			float p0[2];

			memcpy(p0, (const uint8_t *)e->arrays[0].pointer + (size_t)first * (size_t)(e->arrays[0].stride != 0 ?
			    e->arrays[0].stride : 4 * e->arrays[0].size), sizeof(p0));
			if (p0[0] == 0 && p0[1] == 0) {
				told++;
				say("redwood-gl: one colour? frame %u draw %u, program %u into %u: no (%s; colours type %#x size %d)\n",
				    e->frames + 1, e->draws, e->program, e->colour, why, e->arrays[1].type, e->arrays[1].size);
			}
		}
		return false;
	}
	glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
	glGetBooleanv(GL_COLOR_WRITEMASK_Q, mask);
	if (!enabled || !mask[0] || !mask[1] || !mask[2] || !mask[3]) {
		if (told++ < 40) {
			say("redwood-gl: one colour? program %u: no (colour array %s, mask %d%d%d%d)\n", e->program,
			    enabled ? "on" : "off", mask[0], mask[1], mask[2], mask[3]);
		}
		return false;
	}
	for (GLsizei i = 0; i < count; i++) {
		unsigned vertex = indices == NULL ? (unsigned)(first + i) : type == GL_UNSIGNED_SHORT ?
		    ((const uint16_t *)indices)[i] : type == GL_UNSIGNED_BYTE ? ((const uint8_t *)indices)[i] :
		    ((const uint32_t *)indices)[i];
		GLsizei pstride = e->arrays[0].stride != 0 ? e->arrays[0].stride : (GLsizei)(4 * e->arrays[0].size);
		GLsizei cstride = e->arrays[1].stride != 0 ? e->arrays[1].stride : 8;
		float place[2], here[4];
		uint16_t halves[4];

		memcpy(place, (const uint8_t *)e->arrays[0].pointer + (size_t)vertex * (size_t)pstride, sizeof(place));
		memcpy(halves, (const uint8_t *)e->arrays[1].pointer + (size_t)vertex * (size_t)cstride, sizeof(halves));
		for (unsigned k = 0; k < 4; k++) {
			here[k] = half_float(halves[k]);
		}
		if (i == 0) {
			memcpy(colour, here, sizeof(colour));
		} else if (memcmp(colour, here, sizeof(colour)) != 0) {
			return false;                   /* (not one colour: a gradient) */
		}
		for (unsigned axis = 0; axis < 2; axis++) {
			low[axis] = place[axis] < low[axis] ? place[axis] : low[axis];
			high[axis] = place[axis] > high[axis] ? place[axis] : high[axis];
		}
	}
	glGetIntegerv(GL_VIEWPORT, view);
	/* the corners, through CoreAnimation's matrix, at the corners of the viewport (either way up) */
	for (unsigned c = 0; c < 4; c++) {
		float x = c & 1 ? high[0] : low[0], y = c & 2 ? high[1] : low[1];
		float w = m[3] * x + m[7] * y + m[15];

		if (w == 0) {
			return false;
		}
		float nx = (m[0] * x + m[4] * y + m[12]) / w, ny = (m[1] * x + m[5] * y + m[13]) / w;

		if (__builtin_fabsf(__builtin_fabsf(nx) - 1) > 0.002f || __builtin_fabsf(__builtin_fabsf(ny) - 1) > 0.002f) {
			if (told++ < 40) {
				say("redwood-gl: one colour? program %u: no (corner %g,%g goes to %g,%g)\n", e->program, (double)x,
				    (double)y, (double)nx, (double)ny);
			}
			return false;
		}
	}
	if (high[0] - low[0] < (float)view[2] - 0.5f || high[1] - low[1] < (float)view[3] - 0.5f) {
		if (told++ < 40) {
			say("redwood-gl: one colour? program %u: no (%g x %g, the viewport %d x %d)\n", e->program,
			    (double)(high[0] - low[0]), (double)(high[1] - low[1]), view[2], view[3]);
		}
		return false;
	}
	{
		GLfloat was[4];
		GLint box[4];
		GLboolean boxed = glIsEnabled(GL_SCISSOR_TEST);

		clear_now(e);
		glGetFloatv(GL_COLOR_CLEAR_VALUE, was);
		glGetIntegerv(GL_SCISSOR_BOX, box);
		glEnable(GL_SCISSOR_TEST);
		glScissor(view[0], view[1], view[2], view[3]);
		glClearColor(colour[0], colour[1], colour[2], colour[3]);
		glClear(GL_COLOR_BUFFER_BIT);
		glClearColor(was[0], was[1], was[2], was[3]);
		glScissor(box[0], box[1], box[2], box[3]);
		if (!boxed) {
			glDisable(GL_SCISSOR_TEST);
		}
	}
	solid_clears++;
	return true;
}


/*
 * fix25: a draw into the display's picture, scissored to the box it covers. CoreAnimation goes back to the display's
 * picture some ten times a frame on the widgets page (fix24's trace: 141 draws, ~40 changes of framebuffer: every
 * material behind a widget reads what is under it, so the GPU has to end the display's pass, and start it again after),
 * and each new pass loaded every tile of the 828 x 1792 picture and wrote every one back, for a draw of 120 x 56. The
 * GPU driver renders only the box its passes' viewport and scissor reach (Panfrost's batch bounds), so each draw
 * here is given a scissor of its own corners (through CoreAnimation's matrix), a few pixels wider. glscissorfit=0: off.
 */
static int scissor_fit_on = 1;
static bool fit_boxed;
static GLint fit_box[4];

static bool
scissor_fit(struct eagl *e, GLenum type, const void *indices, GLint first, GLsizei count)
{
	struct image *image;
	const GLfloat *m = e->matrix;
	GLint view[4], size;
	GLsizei stride;
	float low[2] = { 1e30f, 1e30f }, high[2] = { -1e30f, -1e30f };
	int x0, y0, x1, y1;

	/*
	 * fix29: every framebuffer, not only the display's (fix28's chains: the battery widgets were drawn into a texture
	 * of CoreAnimation's the size of the screen, 828 x 1792, a box of 140 x 145 in it, 34 ms a batch: every tile of it
	 * loaded and stored for that box)
	 */
	(void)image;
	if (!scissor_fit_on || e->framebuffer == 0) {
		return false;
	}
	if (m == NULL) {
		fit_no[0]++;
		return false;
	}
	if (count <= 0 || count > 4096) {
		fit_no[1]++;
		return false;
	}
	if (e->arrays[0].pointer == NULL || e->arrays[0].type != GL_FLOAT || e->arrays[0].size < 2) {
		fit_no[2]++;
		return false;
	}
	size = e->arrays[0].size;
	stride = e->arrays[0].stride != 0 ? e->arrays[0].stride : (GLsizei)(4 * size);
	for (GLsizei i = 0; i < count; i++) {
		unsigned vertex = indices == NULL ? (unsigned)(first + i) : type == GL_UNSIGNED_SHORT ?
		    ((const uint16_t *)indices)[i] : type == GL_UNSIGNED_BYTE ? ((const uint8_t *)indices)[i] :
		    ((const uint32_t *)indices)[i];
		float v[4] = { 0, 0, 0, 1 };

		memcpy(v, (const uint8_t *)e->arrays[0].pointer + (size_t)vertex * (size_t)stride, (size_t)(size < 4 ? size : 4) * 4);
		float w = m[3] * v[0] + m[7] * v[1] + m[11] * v[2] + m[15] * v[3];

		if (!(w > 1e-6f)) {
			fit_no[3]++;
			return false;           /* (behind the eye, or no matrix of ours: leave it whole) */
		}
		float x = (m[0] * v[0] + m[4] * v[1] + m[8] * v[2] + m[12] * v[3]) / w;
		float y = (m[1] * v[0] + m[5] * v[1] + m[9] * v[2] + m[13] * v[3]) / w;

		if (!(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) {
			fit_no[4]++;
			return false;
		}
		low[0] = x < low[0] ? x : low[0];
		high[0] = x > high[0] ? x : high[0];
		low[1] = y < low[1] ? y : low[1];
		high[1] = y > high[1] ? y : high[1];
	}
	glGetIntegerv(GL_VIEWPORT, view);
	x0 = view[0] + (int)((low[0] + 1) * 0.5f * (float)view[2]) - 3;
	x1 = view[0] + (int)((high[0] + 1) * 0.5f * (float)view[2]) + 4;
	y0 = view[1] + (int)((low[1] + 1) * 0.5f * (float)view[3]) - 3;
	y1 = view[1] + (int)((high[1] + 1) * 0.5f * (float)view[3]) + 4;
	fit_boxed = glIsEnabled(GL_SCISSOR_TEST);
	glGetIntegerv(GL_SCISSOR_BOX, fit_box);
	if (fit_boxed) {
		/* (within the scissor CoreAnimation has set) */
		x0 = x0 > fit_box[0] ? x0 : fit_box[0];
		y0 = y0 > fit_box[1] ? y0 : fit_box[1];
		x1 = x1 < fit_box[0] + fit_box[2] ? x1 : fit_box[0] + fit_box[2];
		y1 = y1 < fit_box[1] + fit_box[3] ? y1 : fit_box[1] + fit_box[3];
	}
	x0 = x0 > view[0] ? x0 : view[0];
	y0 = y0 > view[1] ? y0 : view[1];
	x1 = x1 < view[0] + view[2] ? x1 : view[0] + view[2];
	y1 = y1 < view[1] + view[3] ? y1 : view[1] + view[3];
	if (x1 <= x0 || y1 <= y0) {
		x1 = x0 + 1;            /* (nothing of it on the picture: a box of one pixel, not the whole) */
		y1 = y0 + 1;
	}
	if (!fit_boxed) {
		glEnable(GL_SCISSOR_TEST);
	}
	glScissor(x0, y0, x1 - x0, y1 - y0);
	fit_yes++;
	return true;
}

static void
scissor_unfit(void)
{
	glScissor(fit_box[0], fit_box[1], fit_box[2], fit_box[3]);
	if (!fit_boxed) {
		glDisable(GL_SCISSOR_TEST);
	}
}

/*
 * fix38: CoreAnimation's lines as quads. Here CoreAnimation fills a shape -- the battery widget's ring, the charging
 * symbol, glyphs -- span by span: it works out on the processor how much of each row of pixels the shape covers and
 * draws every row as a GL_LINES segment one pixel high, the coverage in its alpha, added up (ONE, ONE). fix36's trace:
 * six such draws of 768 lines in a 9-draw batch of 32-43 ms; fix37 (those draws left out, glskip=54): the widgets page
 * no longer had a chain over 5 ms. The pixels are few; what costs is the GPU's handling of the lines themselves. So a
 * line is drawn as the two triangles of the rectangle it rasterizes to: along it, from end to end, as wide as the line
 * width across it (one pixel), the width measured in pixels through CoreAnimation's matrix and the viewport. For a
 * row's span (both ends on pixel centres) that covers the very pixels the line did, with the same colours, blending and
 * program. Only where it can be done exactly: GL_LINES, client-side arrays (no buffer bound), a flat 2D matrix, at most
 * LINE_QUADS_MAX lines; anything else is drawn as it came. gllinequads=0: off.
 */
#define GL_LINE_WIDTH                           0x0b21
#define GL_ARRAY_BUFFER_BINDING                 0x8894
#ifndef GL_VERTEX_ATTRIB_ARRAY_ENABLED
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED          0x8622
#endif
#define GL_VERTEX_ATTRIB_ARRAY_SIZE             0x8623
#define GL_VERTEX_ATTRIB_ARRAY_STRIDE           0x8624
#define GL_VERTEX_ATTRIB_ARRAY_TYPE             0x8625
#define GL_VERTEX_ATTRIB_ARRAY_NORMALIZED       0x886a
#define GL_VERTEX_ATTRIB_ARRAY_POINTER          0x8645
#define GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING   0x889f
#define LINE_QUADS_ATTRIBS      8
#define LINE_QUADS_MAX          65536

struct attrib_view {
	bool on;
	const uint8_t *pointer;
	GLint size, stride, normalized;
	GLenum type;
	size_t bytes, step;
};

static int line_quads_on = 1;
static unsigned long line_quads_draws, line_quads_lines, line_quads_refused[5];
static float line_quads_widths[4];
static unsigned line_quads_width_count;

static size_t
attrib_type_bytes(GLenum type)
{
	switch (type) {
	case 0x1400: case 0x1401:               /* GL_BYTE, GL_UNSIGNED_BYTE */
		return 1;
	case 0x1402: case 0x1403: case 0x140b:  /* GL_SHORT, GL_UNSIGNED_SHORT, GL_HALF_FLOAT */
		return 2;
	case 0x1404: case 0x1405: case 0x1406:  /* GL_INT, GL_UNSIGNED_INT, GL_FLOAT */
		return 4;
	default:
		return 0;
	}
}

/*
 * fix39: CoreAnimation's spans as one mask a draw. fix38 drew each span as two triangles; the batches carrying them
 * still cost ~14.5 ms (9 draws, 6 of them spans, into textures of 213x454 and 796x902 alike: the cost goes with the
 * primitives, not the pixels). Where the result can be worked out exactly, the spans are not sent at all: their
 * pixels are added up on the processor into a texture the size of the box they cover, and that texture is drawn once,
 * one quad, with CoreAnimation's blending as it is. Exact when: the program is CoreAnimation's span program (colour
 * passed on as given, written premultiplied: solid_note_program), blending is ONE, ONE with FUNC_ADD for colour and
 * alpha (each span's pixels added, as the GPU would, each quantized to 8 bits first), the line width 1, the target 8
 * bits a channel, and every line a row's span with both ends on pixel centres. Otherwise fix38's quads.
 * glspanmask=0: off.
 */
#define GL_CURRENT_PROGRAM                      0x8b8d
#define GL_BLEND_EQUATION_RGB                   0x8009
#define GL_BLEND_EQUATION_ALPHA                 0x883d
#define GL_BLEND_SRC_ALPHA_Q                    0x80cb
#define GL_BLEND_DST_ALPHA_Q                    0x80ca
#define GL_FUNC_ADD_Q                           0x8006
#define GL_CURRENT_VERTEX_ATTRIB                0x8626
#define GL_PIXEL_UNPACK_BUFFER_BINDING          0x88ef
#define GL_ACTIVE_TEXTURE_Q                     0x84e0
#define GL_TEXTURE_MIN_FILTER_Q                 0x2801
#define GL_CLAMP_TO_EDGE_Q                      0x812f
#define GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE      0x8212
#define GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE    0x8213
#define GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE     0x8214
#define GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE    0x8215
#define GL_TRIANGLE_STRIP_Q                     0x0005
#define SPAN_MASK_PIXELS                        (1u << 20)

static int span_mask_on = 1;
static unsigned long span_mask_draws, span_mask_spans, span_mask_refused[8];

static const char span_mask_vertex[] =
    "#version 300 es\n"
    "uniform highp vec4 box;\n"
    "in highp vec2 vertex_position;\n"
    "out highp vec2 place;\n"
    "void main() {\n"
    "  place = vertex_position;\n"
    "  gl_Position = vec4(mix(box.xy, box.zw, vertex_position), 0.0, 1.0);\n"
    "}\n";
static const char span_mask_fragment[] =
    "#version 300 es\n"
    "uniform lowp sampler2D mask;\n"
    "in highp vec2 place;\n"
    "out lowp vec4 colour;\n"
    "void main() {\n"
    "  colour = texture(mask, place);\n"
    "}\n";

static float
attrib_component(const struct attrib_view *a, const uint8_t *at, GLint c)
{
	if (c >= a->size) {
		return c == 3 ? 1.0f : 0.0f;
	}
	switch (a->type) {
	case GL_FLOAT: {
		float value;

		memcpy(&value, at + 4 * c, 4);
		return value;
	}
	case GL_HALF_FLOAT: {
		uint16_t half;

		memcpy(&half, at + 2 * c, 2);
		return half_float(half);
	}
	case GL_UNSIGNED_BYTE:
		return a->normalized ? (float)at[c] / 255.0f : (float)at[c];
	default:
		return 0;
	}
}

static uint8_t
unorm8(float value)
{
	value = value < 0 ? 0 : value > 1 ? 1 : value;
	return (uint8_t)(value * 255.0f + 0.5f);
}

static bool
span_mask(struct eagl *e, const struct attrib_view *a, GLenum type, const void *indices, GLint first, GLsizei lines,
    const GLint view[4], const GLfloat *m, float w, GLfloat width)
{
	static __thread uint16_t *sum;
	static __thread uint8_t *bytes;
	static __thread size_t sum_room;
	static const GLfloat corners[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
	GLint program = 0, value = 0, colour_at, bits[4], unit = 0, bound = 0, row_length = 0, alignment = 4;
	GLint x0 = 0x7fffffff, y0 = 0x7fffffff, x1 = -0x7fffffff, y1 = -0x7fffffff, boxw, boxh;
	GLenum blend[6] = { GL_BLEND_SRC_RGB, GL_BLEND_DST_RGB, GL_BLEND_SRC_ALPHA_Q, GL_BLEND_DST_ALPHA_Q,
	    GL_BLEND_EQUATION_RGB, GL_BLEND_EQUATION_ALPHA };
	GLint wanted[6] = { 1, 1, 1, 1, GL_FUNC_ADD_Q, GL_FUNC_ADD_Q };
	float constant[4] = { 0, 0, 0, 1 };
	const struct attrib_view *colour;
	GLuint texture;

	if (!span_mask_on) {
		return false;
	}
	glGetIntegerv(GL_CURRENT_PROGRAM, &program);
	if (program <= 0 || program >= SOLID_PROGRAMS || !(span_program[program >> 3] & (1u << (program & 7)))) {
		span_mask_refused[0]++;
		return false;
	}
	if (width != 1 || !glIsEnabled(GL_BLEND) || e->framebuffer == 0) {
		span_mask_refused[1]++;
		return false;
	}
	for (unsigned k = 0; k < 6; k++) {
		glGetIntegerv(blend[k], &value);
		if (value != wanted[k]) {
			span_mask_refused[1]++;
			return false;
		}
	}
	glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &bits[0]);
	glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE, &bits[1]);
	glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE, &bits[2]);
	glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE, &bits[3]);
	if (bits[0] != 8 || bits[1] != 8 || bits[2] != 8 || bits[3] != 8) {
		span_mask_refused[2]++;
		return false;
	}
	glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &value);
	if (value != 0) {
		span_mask_refused[3]++;
		return false;
	}
	colour_at = glGetAttribLocation((GLuint)program, "vertex_color");
	if (colour_at < 0 || colour_at >= LINE_QUADS_ATTRIBS) {
		span_mask_refused[3]++;
		return false;
	}
	colour = &a[colour_at];
	if (colour->on) {
		if (colour->type != GL_FLOAT && colour->type != GL_HALF_FLOAT && !(colour->type == GL_UNSIGNED_BYTE &&
		    colour->normalized)) {
			span_mask_refused[3]++;
			return false;
		}
	} else {
		glGetVertexAttribfv((GLuint)colour_at, GL_CURRENT_VERTEX_ATTRIB, constant);
	}
	/* first pass: every line a row's span with its ends on pixel centres; the box they cover */
	for (int pass = 0; pass < 2; pass++) {
		if (pass == 1) {
			size_t need;

			boxw = x1 - x0;
			boxh = y1 - y0;
			if (boxw <= 0 || boxh <= 0) {
				span_mask_draws++;
				return true;            /* (nothing to draw: spans of no length) */
			}
			if (boxw > 2048 || boxh > 2048 || (size_t)boxw * (size_t)boxh > SPAN_MASK_PIXELS) {
				span_mask_refused[5]++;
				return false;
			}
			need = (size_t)boxw * (size_t)boxh * 4;
			if (sum_room < need) {
				uint16_t *grown = realloc(sum, need * sizeof(uint16_t));
				uint8_t *grown_bytes = realloc(bytes, need);

				if (grown != NULL) {
					sum = grown;
				}
				if (grown_bytes != NULL) {
					bytes = grown_bytes;
				}
				if (grown == NULL || grown_bytes == NULL) {
					return false;
				}
				sum_room = need;
			}
			memset(sum, 0, need * sizeof(uint16_t));
		}
		for (GLsizei l = 0; l < lines; l++) {
			unsigned v[2];
			float px[2], py[2], c[2][4];

			for (unsigned k = 0; k < 2; k++) {
				GLsizei at = 2 * l + (GLsizei)k;
				float x, y;

				v[k] = indices == NULL ? (unsigned)(first + at) : type == GL_UNSIGNED_SHORT ?
				    ((const uint16_t *)indices)[at] : type == GL_UNSIGNED_BYTE ? ((const uint8_t *)indices)[at] :
				    ((const uint32_t *)indices)[at];
				memcpy(&x, a[0].pointer + (size_t)v[k] * a[0].step, 4);
				memcpy(&y, a[0].pointer + (size_t)v[k] * a[0].step + 4, 4);
				px[k] = (float)view[0] + ((m[0] * x + m[4] * y + m[12]) / w + 1) * (float)view[2] / 2;
				py[k] = (float)view[1] + ((m[1] * x + m[5] * y + m[13]) / w + 1) * (float)view[3] / 2;
				if (pass == 1) {
					for (GLint ch = 0; ch < 4; ch++) {
						c[k][ch] = colour->on ? attrib_component(colour, colour->pointer +
						    (size_t)v[k] * colour->step, ch) : constant[ch];
					}
				}
			}
			{
				float fy = py[0] - __builtin_floorf(py[0]);
				float fx0 = px[0] - __builtin_floorf(px[0]), fx1 = px[1] - __builtin_floorf(px[1]);

				if (__builtin_fabsf(py[0] - py[1]) > 0.01f || __builtin_fabsf(fy - 0.5f) > 0.01f ||
				    __builtin_fabsf(fx0 - 0.5f) > 0.01f || __builtin_fabsf(fx1 - 0.5f) > 0.01f) {
					span_mask_refused[4]++;
					return false;
				}
			}
			{
				GLint row = (GLint)__builtin_floorf(py[0]);
				float left = px[0] < px[1] ? px[0] : px[1], right = px[0] < px[1] ? px[1] : px[0];
				GLint from = (GLint)__builtin_floorf(left + 0.01f), to = (GLint)__builtin_floorf(right + 0.01f);

				if (to <= from) {
					continue;       /* (no length: no pixel) */
				}
				if (pass == 0) {
					x0 = from < x0 ? from : x0;
					x1 = to > x1 ? to : x1;
					y0 = row < y0 ? row : y0;
					y1 = row + 1 > y1 ? row + 1 : y1;
					continue;
				}
				for (GLint i = from; i < to; i++) {
					float t = ((float)i + 0.5f - px[0]) / (px[1] - px[0]);
					float r, g, b, al;
					uint16_t *at = sum + ((size_t)(row - y0) * (size_t)boxw + (size_t)(i - x0)) * 4;

					t = t < 0 ? 0 : t > 1 ? 1 : t;
					r = c[0][0] + t * (c[1][0] - c[0][0]);
					g = c[0][1] + t * (c[1][1] - c[0][1]);
					b = c[0][2] + t * (c[1][2] - c[0][2]);
					al = c[0][3] + t * (c[1][3] - c[0][3]);
					at[0] += unorm8(r * al);
					at[1] += unorm8(g * al);
					at[2] += unorm8(b * al);
					at[3] += unorm8(al);
				}
				if (pass == 1) {
					span_mask_spans++;
				}
			}
		}
	}
	for (size_t i = 0; i < (size_t)boxw * (size_t)boxh * 4; i++) {
		bytes[i] = sum[i] > 255 ? 255 : (uint8_t)sum[i];
	}
	/* the mask, once: a texture of ours (a ring of them, so one the GPU may still read is not filled again) */
	if (e->span_mask_program == 0) {
		GLint was = 0;

		e->span_mask_program = vblur_program(span_mask_vertex, span_mask_fragment, "fix39 span mask");
		if (e->span_mask_program == 0) {
			span_mask_on = 0;
			return false;
		}
		e->span_mask_box = glGetUniformLocation(e->span_mask_program, "box");
		glGetIntegerv(GL_CURRENT_PROGRAM, &was);
		glUseProgram(e->span_mask_program);
		glUniform1i(glGetUniformLocation(e->span_mask_program, "mask"), 0);
		glUseProgram((GLuint)was);
	}
	glGetIntegerv(GL_ACTIVE_TEXTURE_Q, &unit);
	glActiveTexture(GL_TEXTURE0);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
	glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
	texture = e->span_mask_textures[e->span_mask_next % 16];
	if (texture == 0) {
		glGenTextures(1, &texture);
		e->span_mask_textures[e->span_mask_next % 16] = texture;
		glBindTexture(GL_TEXTURE_2D, texture);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER_Q, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE_Q);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE_Q);
	}
	e->span_mask_next++;
	cause_phase = "span-mask";
	glBindTexture(GL_TEXTURE_2D, texture);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, boxw, boxh, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
	glUseProgram(e->span_mask_program);
	glUniform4f(e->span_mask_box, ((float)x0 - (float)view[0]) / ((float)view[2] / 2) - 1,
	    ((float)y0 - (float)view[1]) / ((float)view[3] / 2) - 1, ((float)x1 - (float)view[0]) / ((float)view[2] / 2) - 1,
	    ((float)y1 - (float)view[1]) / ((float)view[3] / 2) - 1);
	glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, corners);
	glDrawArrays(GL_TRIANGLE_STRIP_Q, 0, 4);
	/* and everything as it was */
	glVertexAttribPointer(0, a[0].size, a[0].type, (GLboolean)a[0].normalized, a[0].stride, a[0].pointer);
	glUseProgram((GLuint)program);
	glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
	glActiveTexture((GLenum)unit);
	glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
	glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
	cause_phase = NULL;
	span_mask_draws++;
	if ((span_mask_draws & 1023) == 1) {
		say("redwood-gl: fix39: %lu span draws as masks (%lu spans, last box %dx%d); refused: %lu program, %lu blend/width, "
		    "%lu target, %lu colour/unpack, %lu not spans, %lu box\n", span_mask_draws, span_mask_spans, boxw, boxh,
		    span_mask_refused[0], span_mask_refused[1], span_mask_refused[2], span_mask_refused[3], span_mask_refused[4],
		    span_mask_refused[5]);
	}
	return true;
}

static bool
line_quads(struct eagl *e, GLenum mode, GLenum type, const void *indices, GLint first, GLsizei count)
{
	static __thread uint8_t *out[LINE_QUADS_ATTRIBS];
	static __thread size_t room[LINE_QUADS_ATTRIBS];
	struct attrib_view a[LINE_QUADS_ATTRIBS];
	const GLfloat *m = e->matrix;
	GLint view[4], binding = 0;
	GLfloat width = 1;
	GLsizei lines = count / 2, made = 0;
	float j00, j01, j10, j11, det, w;

	if (!line_quads_on || mode != GL_LINES || lines < 1) {
		return false;
	}
	if (lines > LINE_QUADS_MAX || m == NULL) {
		line_quads_refused[0]++;
		return false;
	}
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &binding);
	if (binding != 0) {
		line_quads_refused[1]++;
		return false;
	}
	for (GLuint i = 0; i < LINE_QUADS_ATTRIBS; i++) {
		GLint on = 0, buffer = 0, kind = 0;
		void *pointer = NULL;

		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
		a[i].on = on != 0;
		if (!a[i].on) {
			continue;
		}
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a[i].size);
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a[i].stride);
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &kind);
		glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a[i].normalized);
		glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
		a[i].type = (GLenum)kind;
		a[i].pointer = pointer;
		a[i].bytes = (size_t)(a[i].size > 0 && a[i].size <= 4 ? a[i].size : 0) * attrib_type_bytes(a[i].type);
		a[i].step = a[i].stride != 0 ? (size_t)a[i].stride : a[i].bytes;
		if (buffer != 0 || a[i].pointer == NULL || a[i].bytes == 0) {
			line_quads_refused[2]++;
			return false;
		}
	}
	/* the position: attribute 0, two floats at least (CoreAnimation's, as fix20 and fix25 read it) */
	if (!a[0].on || a[0].type != GL_FLOAT || a[0].size < 2) {
		line_quads_refused[3]++;
		return false;
	}
	/* pixels per unit along x and y: CoreAnimation's matrix (column by column), flat, then the viewport */
	if (__builtin_fabsf(m[3]) > 1e-6f || __builtin_fabsf(m[7]) > 1e-6f || (w = m[15]) == 0) {
		line_quads_refused[4]++;
		return false;
	}
	glGetIntegerv(GL_VIEWPORT, view);
	j00 = m[0] / w * (float)view[2] / 2;
	j01 = m[4] / w * (float)view[2] / 2;
	j10 = m[1] / w * (float)view[3] / 2;
	j11 = m[5] / w * (float)view[3] / 2;
	det = j00 * j11 - j01 * j10;
	if (__builtin_fabsf(det) < 1e-9f) {
		line_quads_refused[4]++;
		return false;
	}
	glGetFloatv(GL_LINE_WIDTH, &width);
	if (width <= 0) {
		width = 1;
	}
	{
		unsigned k;

		for (k = 0; k < line_quads_width_count && line_quads_widths[k] != width; k++) {
		}
		if (k == line_quads_width_count && k < 4) {
			line_quads_widths[line_quads_width_count++] = width;
			say("redwood-gl: fix38: lines drawn as quads, line width %g (program %u, %d lines)\n", (double)width,
			    e->program, (int)lines);
		}
	}
	if (span_mask(e, a, type, indices, first, lines, view, m, w, width)) {
		return true;            /* fix39: one mask for the draw's spans */
	}
	for (GLuint i = 0; i < LINE_QUADS_ATTRIBS; i++) {
		size_t need = (size_t)lines * 6 * (a[i].on ? a[i].bytes : 0);

		if (a[i].on && room[i] < need) {
			uint8_t *grown = realloc(out[i], need);

			if (grown == NULL) {
				return false;
			}
			out[i] = grown;
			room[i] = need;
		}
	}
	for (GLsizei l = 0; l < lines; l++) {
		unsigned v[2];
		float p[2][2], dx, dy, length, nx, ny, ux, uy;

		for (unsigned k = 0; k < 2; k++) {
			GLsizei at = 2 * l + (GLsizei)k;

			v[k] = indices == NULL ? (unsigned)(first + at) : type == GL_UNSIGNED_SHORT ?
			    ((const uint16_t *)indices)[at] : type == GL_UNSIGNED_BYTE ? ((const uint8_t *)indices)[at] :
			    ((const uint32_t *)indices)[at];
			memcpy(p[k], a[0].pointer + (size_t)v[k] * a[0].step, sizeof(p[k]));
		}
		/* the line in pixels; across it, half the width; that, back in CoreAnimation's units */
		dx = j00 * (p[1][0] - p[0][0]) + j01 * (p[1][1] - p[0][1]);
		dy = j10 * (p[1][0] - p[0][0]) + j11 * (p[1][1] - p[0][1]);
		length = __builtin_sqrtf(dx * dx + dy * dy);
		if (length < 1e-6f) {
			continue;               /* (a line of no length draws nothing) */
		}
		nx = -dy / length * width / 2;
		ny = dx / length * width / 2;
		ux = (j11 * nx - j01 * ny) / det;
		uy = (-j10 * nx + j00 * ny) / det;
		/* the two triangles: (0+, 1+, 0-), (0-, 1+, 1-) */
		{
			static const unsigned end[6] = { 0, 1, 0, 0, 1, 1 };
			static const float side[6] = { 1, 1, -1, -1, 1, -1 };

			for (unsigned c = 0; c < 6; c++) {
				GLsizei to = made * 6 + (GLsizei)c;

				for (GLuint i = 0; i < LINE_QUADS_ATTRIBS; i++) {
					if (a[i].on) {
						memcpy(out[i] + (size_t)to * a[i].bytes, a[i].pointer + (size_t)v[end[c]] * a[i].step,
						    a[i].bytes);
					}
				}
				{
					float corner[2] = { p[end[c]][0] + side[c] * ux, p[end[c]][1] + side[c] * uy };

					memcpy(out[0] + (size_t)to * a[0].bytes, corner, sizeof(corner));
				}
			}
		}
		made++;
	}
	for (GLuint i = 0; i < LINE_QUADS_ATTRIBS; i++) {
		if (a[i].on) {
			glVertexAttribPointer(i, a[i].size, a[i].type, (GLboolean)a[i].normalized, 0, out[i]);
		}
	}
	if (made != 0) {
		glDrawArrays(GL_TRIANGLES, 0, made * 6);
	}
	for (GLuint i = 0; i < LINE_QUADS_ATTRIBS; i++) {
		if (a[i].on) {
			glVertexAttribPointer(i, a[i].size, a[i].type, (GLboolean)a[i].normalized, a[i].stride, a[i].pointer);
		}
	}
	line_quads_draws++;
	line_quads_lines += (unsigned long)made;
	if ((line_quads_draws & 4095) == 1) {
		say("redwood-gl: fix38: %lu line draws as quads (%lu lines); refused: %lu many/no matrix, %lu buffer bound, "
		    "%lu array, %lu position, %lu matrix\n", line_quads_draws, line_quads_lines, line_quads_refused[0],
		    line_quads_refused[1], line_quads_refused[2], line_quads_refused[3], line_quads_refused[4]);
	}
	return true;
}

static void
my_glDrawArrays(void *context, GLenum mode, GLint first, GLsizei count)
{
	struct eagl *e = context;
	GLint enabled[4] = { 1, 1, 1, 1 };
	bool plain;

	EAGL_ENTER(e, 0x210);
	drawing(e);
	count_spans(e, mode, count);
	e->draws++;
	e->triangles += triangles_of(mode, count);
	if (eagl_tracing) {
		eagl_trace("glDrawArrays(%#x, %d, %d)\n", mode, first, count);
		trace_draw(e, 0, NULL, first, count);
	}
	if (trace_placing) {
		trace_placed_draw(e, mode, 0, NULL, first, count);
	}
	if (skipping != 0 && skip_draw(e)) {
		/* glskip=N: nothing is drawn, so that what this program puts there can be seen missing */
	} else if (solid_clear(e, mode, 0, NULL, first, count)) {
		/* fix20: a clear instead */
	} else {
		/* fix25: the scissor around the draw only (what group_draw_begin and plain_draw_begin do first is theirs) */
		bool fitted;

		if (group_draw_begin(e, enabled)) {
			fitted = false;         /* (a group's draws are its own business) */
			fit_no[5]++;
			glDrawArrays(mode, first, count);
			if (fitted) {
				scissor_unfit();
			}
			group_draw_end(e, enabled);
		} else {
			plain = plain_draw_begin(e, enabled);
			fitted = scissor_fit(e, 0, NULL, first, count);
			if (!line_quads(e, mode, 0, NULL, first, count)) {      /* fix38 */
				glDrawArrays(mode, first, count);
			}
			if (fitted) {
				scissor_unfit();
			}
			if (plain) {
				plain_draw_end(e, enabled);
			}
		}
	}
	if (trace_listed) {
		trace_placed_look(e);
	}
	EAGL_LEAVE(e, 0x210);
	if (eagl_tracing) {
		trace_pixels(e);
	}
}

static void
my_glDrawElements(void *context, GLenum mode, GLsizei count, GLenum type, const void *indices)
{
	struct eagl *e = context;
	GLint enabled[4] = { 1, 1, 1, 1 };
	bool plain;

	EAGL_ENTER(e, 0x220);
	drawing(e);
	count_spans(e, mode, count);
	e->draws++;
	e->triangles += triangles_of(mode, count);
	if (eagl_tracing) {
		eagl_trace("glDrawElements(%#x, %d, %#x, %p)\n", mode, count, type, indices);
		trace_draw(e, type, indices, 0, count);
	}
	if (trace_placing) {
		trace_placed_draw(e, mode, type, indices, 0, count);
	}
	if (skipping != 0 && skip_draw(e)) {
		/* glskip=N: see my_glDrawArrays */
	} else if (solid_clear(e, mode, type, indices, 0, count)) {
		/* fix20: a clear instead */
	} else {
		/* fix25: the scissor around the draw only (what group_draw_begin and plain_draw_begin do first is theirs) */
		bool fitted;

		if (group_draw_begin(e, enabled)) {
			fitted = false;         /* (a group's draws are its own business) */
			fit_no[5]++;
			glDrawElements(mode, count, type, indices);
			if (fitted) {
				scissor_unfit();
			}
			group_draw_end(e, enabled);
		} else {
			plain = plain_draw_begin(e, enabled);
			fitted = scissor_fit(e, type, indices, 0, count);
			if (!line_quads(e, mode, type, indices, 0, count)) {     /* fix38 */
				glDrawElements(mode, count, type, indices);
			}
			if (fitted) {
				scissor_unfit();
			}
			if (plain) {
				plain_draw_end(e, enabled);
			}
		}
	}
	if (trace_listed) {
		trace_placed_look(e);
	}
	EAGL_LEAVE(e, 0x220);
	if (eagl_tracing) {
		trace_pixels(e);
	}
}

static void
my_glFinish(void *context)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x2d0);
	if (eagl_tracing) {
		eagl_trace("glFinish()\n");
	}
	clear_now(e);
	glFinish();
	frame_end(e, true);
	EAGL_LEAVE(e, 0x2d0);
}

static void
my_glFlush(void *context)
{
	struct eagl *e = context;
	uint64_t began;

	EAGL_ENTER(e, 0x2d8);
	if (eagl_tracing) {
		eagl_trace("glFlush()\n");
	}
	clear_now(e);
	began = now_us();
	glFlush();
	e->flushing += now_us() - began;
	frame_end(e, false);
	EAGL_LEAVE(e, 0x2d8);
}

/* APPLE_fence: wait for one object to be done with. Everything is done with after glFinish. */
static void
my_glFinishObjectAPPLE(void *context, GLenum object, GLint name)
{
	struct eagl *e = context;

	(void)object;
	(void)name;
	EAGL_ENTER(e, 0xeb8);
	clear_now(e);
	glFinish();
	frame_end(e, true);
	EAGL_LEAVE(e, 0xeb8);
}

static void
my_glDeleteTextures(void *context, GLsizei n, const GLuint *textures)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1e0);
	clear_now(e);
	for (GLsizei i = 0; i < n; i++) {
		image_forget(e, textures[i]);
		vblur_forget(e, textures[i]);
		group_forget(e, textures[i]);
		if (textures[i] == e->colour) {
			e->colour = 0;          /* (a texture that is deleted leaves the framebuffer bound) */
		}
	}
	glDeleteTextures(n, textures);
	EAGL_LEAVE(e, 0x1e0);
}

static const GLubyte *
my_glGetString(void *context, GLenum name)
{
	struct eagl *e = context;
	const GLubyte *string;

	EAGL_ENTER(e, 0x3b0);
	/* 0x8a1e is no name of OpenGL ES's; iOS's library answers it (the constructor of CA::OGL::GLESContext asks) */
	string = name == 0x8a1e ? (const GLubyte *)"" : glGetString(name);
	if (name == GL_EXTENSIONS && string != NULL && !fetch_offered) {
		static char without[8192];      /* (the list less that extension: see fetch_offered) */
		size_t used = 0;

		for (const char *word = (const char *)string; *word != 0;) {
			size_t length = strcspn(word, " ");

			if (strncmp(word, "GL_EXT_shader_framebuffer_fetch", 31) != 0 && used + length + 2 < sizeof(without)) {
				memcpy(without + used, word, length);
				used += length;
				without[used++] = ' ';
			}
			word += length + (word[length] == ' ');
		}
		without[used] = 0;
		string = (const GLubyte *)without;
	}
	/* The list of extensions is longer than a line of the log, and it was being cut at 900
	   characters -- which is where one looks to see whether the driver takes a compressed
	   texture of iOS's kind (ASTC). In pieces, then, so that none of it is lost. */
	if (name == GL_EXTENSIONS && string != NULL) {
		size_t length = strlen((const char *)string);

		say("redwood-gl: asked for string %#x, %zu characters:\n", name, length);
		for (size_t at = 0; at < length; at += 700) {
			say("redwood-gl:  %.700s\n", (const char *)string + at);
		}
	} else {
		say("redwood-gl: asked for string %#x: %.900s\n", name, string ? (const char *)string : "(none)");
	}
	EAGL_LEAVE(e, 0x3b0);
	return string;
}

static void
my_glGetIntegerv(void *context, GLenum name, GLint *values)
{
	struct eagl *e = context;
	static unsigned said;

	EAGL_ENTER(e, 0x348);
	glGetIntegerv(name, values);
	if (said < 40) {
		said++;
		say("redwood-gl: asked for number %#x: %d\n", name, values[0]);
	}
	EAGL_LEAVE(e, 0x348);
}

static void
my_glTexImage2D(void *context, GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLint border,
    GLenum format, GLenum type, const void *pixels)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x970);
	if (level == 0) {
		note_format(pixels ? "filled" : "empty", (GLenum)internal, format, type, width, height);
	}
	if (eagl_tracing) {
		eagl_trace("glTexImage2D(%#x, %d, %#x, %d, %d, %d, %#x, %#x, %p)\n", target, level, internal, width, height, border,
		    format, type, pixels);
		if (pixels != NULL && type == 0x140b && format == GL_RGBA) {            /* half floats: the first and the last pixel */
			const uint16_t *half = pixels;

			eagl_trace("    half floats: %#x %#x %#x %#x ... %#x %#x %#x %#x\n", half[0], half[1], half[2], half[3],
			    half[4 * (width - 1)], half[4 * (width - 1) + 1], half[4 * (width - 1) + 2], half[4 * (width - 1) + 3]);
		}
	}
	clear_now(e);
	if (target == GL_TEXTURE_2D && e->unit < 8) {
		group_forget(e, e->bound[e->unit]);
	}
	uint64_t began = slow_calls_us != 0 ? now_us() : 0;
	glTexImage2D(target, level, (GLint)internal_format((GLenum)internal, format), width, height, border, format, type, pixels);
	if (began != 0 && now_us() - began >= slow_calls_us) {
		/* (with glslow=US: which pictures take long to hand over) */
		say("tl: slow-tex %dx%d level %d format %#x type %#x%s %llu at %llu\n", width, height, level, format, type,
		    pixels ? "" : " (empty)", now_us() - began, began);
	}
	EAGL_LEAVE(e, 0x970);
}

/* An upload into part of a texture: a group with a vibrant layer in it is made what it would have been first. */
static void
my_glTexSubImage2D(void *context, GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
    GLenum type, const void *pixels)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x9a0);
	if (eagl_tracing) {
		eagl_trace("glTexSubImage2D(%#x, %d, %d, %d, %d, %d, %#x, %#x, %p)\n", target, level, x, y, width, height, format, type,
		    pixels);
	}
	clear_now(e);
	if (target == GL_TEXTURE_2D && e->unit < 8 && e->groups != NULL) {
		group_read(e, e->bound[e->unit]);
		group_forget(e, e->bound[e->unit]);
	}
	glTexSubImage2D(target, level, x, y, width, height, format, type, pixels);
	EAGL_LEAVE(e, 0x9a0);
}

/* A copy of what is drawn into a texture: both made what they would have been first (see group_draw_begin()). */
static void
my_glCopyTexSubImage2D(void *context, GLenum target, GLint level, GLint x0, GLint y0, GLint x, GLint y, GLsizei width,
    GLsizei height)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1c8);
	if (eagl_tracing) {
		eagl_trace("glCopyTexSubImage2D(%#x, %d, %d, %d, %d, %d, %d, %d)\n", target, level, x0, y0, x, y, width, height);
	}
	clear_now(e);
	if (e->groups != NULL) {
		group_read(e, e->colour);
		if (target == GL_TEXTURE_2D && e->unit < 8) {
			group_read(e, e->bound[e->unit]);
			group_forget(e, e->bound[e->unit]);
		}
	}
	glCopyTexSubImage2D(target, level, x0, y0, x, y, width, height);
	EAGL_LEAVE(e, 0x1c8);
}

extern const void *_dyld_get_shared_cache_range(size_t *length);

/* Where the shared cache was built to be, before it was moved (as src/inject.c has it). */
#define CACHE_BASE 0x180000000UL

/* The callers of this call, as they would be in the cache as built: "ipsw a2s" names them. */
static void
say_callers(const char *what)
{
	uintptr_t callers[5], slide;
	const void *cache;
	size_t length = 0;
	char line[5 * 20 + 1] = "";
	size_t used = 0;

	cache = _dyld_get_shared_cache_range(&length);
	if (cache == NULL) {
		return;
	}
	slide = (uintptr_t)cache - CACHE_BASE;
	callers[0] = (uintptr_t)__builtin_return_address(0);
	callers[1] = (uintptr_t)__builtin_return_address(1);
	callers[2] = (uintptr_t)__builtin_return_address(2);
	callers[3] = (uintptr_t)__builtin_return_address(3);
	callers[4] = (uintptr_t)__builtin_return_address(4);
	for (unsigned i = 0; i < sizeof(callers) / sizeof(callers[0]); i++) {
		if (callers[i] < slide + CACHE_BASE || callers[i] >= slide + CACHE_BASE + length) {
			used += (size_t)snprintf(line + used, sizeof(line) - used, " (not the cache)");
			continue;
		}
		used += (size_t)snprintf(line + used, sizeof(line) - used, " %#lx", callers[i] - slide);
	}
	say("redwood-gl: %s, asked for by%s\n", what, line);
}

/*
 * A coarse look at a picture that arrives as ASTC 4x4, without asking the GPU for anything: a block
 * of it that holds one colour for all its sixteen pixels ("a void extent") carries that colour in
 * its last eight bytes, two bytes a channel, and an encoder writes those wherever the picture is
 * flat. Walking a grid of blocks and printing the top byte of red, green and blue of each therefore
 * shows the picture where it is flat and "??" where it is not -- enough to tell what the picture is.
 */
static void
astc_thumbnail(GLenum internal, GLsizei width, GLsizei height, GLsizei size, const void *data)
{
	const uint8_t *bytes = data;
	unsigned across, down, flat = 0, seen = 0;

	if (internal != 0x93b0 || data == NULL || width <= 0 || height <= 0) {
		return;                         /* only the four-by-four kind, and only with its bytes */
	}
	across = ((unsigned)width + 3) / 4;
	down = ((unsigned)height + 3) / 4;
	if ((size_t)size < (size_t)across * down * 16) {
		return;
	}
	for (unsigned row = 0; row < 16; row++) {
		char line[24 * 7 + 1] = "";
		size_t used = 0;
		unsigned by = down * row / 16;

		for (unsigned column = 0; column < 24; column++) {
			unsigned bx = across * column / 24;
			const uint8_t *block = bytes + 16 * ((size_t)by * across + bx);
			unsigned mode = block[0] | ((unsigned)block[1] << 8);

			seen++;
			if ((mode & 0x1ff) == 0x1fc) {
				flat++;
				used += (size_t)snprintf(line + used, sizeof(line) - used, " %02x%02x%02x",
				    block[9], block[11], block[13]);
			} else {
				used += (size_t)snprintf(line + used, sizeof(line) - used, " ......");
			}
		}
		say("redwood-gl: astc %u x %u, row %u:%s\n", across, down, by, line);
	}
	say("redwood-gl: astc %u x %u: %u of the %u blocks looked at hold one colour\n", across, down, flat, seen);
}

static void
my_glCompressedTexImage2D(void *context, GLenum target, GLint level, GLenum internal, GLsizei width, GLsizei height,
    GLint border, GLsizei size, const void *data)
{
	struct eagl *e = context;

	static unsigned told;

	EAGL_ENTER(e, 0xbe8);
	if (level == 0) {
		note_format("compressed", internal, 0, 0, width, height);
	}
	if (told < 40) {
		(void)glGetError();             /* so that what is left behind is this call's own */
	}
	glCompressedTexImage2D(target, level, internal, width, height, border, size, data);
	/*
	 * A format the driver has not got is refused here, and then the texture stays undefined and
	 * is read as whatever the driver leaves in it -- magenta, with some. The first of these are
	 * written down with what the call left behind, because the errors of every call are only
	 * asked for over the first six hundred frames (see eagl_leave) and the pictures of the
	 * switcher arrive long after that.
	 */
	if (told < 40) {
		GLenum error = glGetError();
		char head[3 * 32 + 1] = "";

		/*
		 * The first blocks, as bytes. A block of ASTC says in its first eleven bits how it is
		 * laid out, and whether it is one of the kinds that only a decoder with the HDR part of
		 * the extension can read -- the driver here has GL_KHR_texture_compression_astc_ldr and
		 * not the HDR one, and an LDR decoder hands back magenta for a block it cannot read.
		 */
		for (unsigned i = 0; data != NULL && i < 32 && (GLsizei)i < size; i++) {
			snprintf(head + 3 * i, 4, " %02x", ((const uint8_t *)data)[i]);
		}
		told++;
		say("redwood-gl: a compressed picture into texture %u: internal format %#x, %d x %d, "
		    "level %d, %d bytes%s, it begins%s\n", e->bound[e->unit], internal, width, height,
		    level, size, error == 0 ? "" : error == 0x500 ? " -- refused, no such format" : " -- refused",
		    head);
		astc_thumbnail(internal, width, height, size, data);
		say_callers("that compressed picture");
	}
	EAGL_LEAVE(e, 0xbe8);
}

static void
my_glBindFramebuffer(void *context, GLenum target, GLuint framebuffer)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1508);
	if (eagl_tracing) {
		eagl_trace("glBindFramebuffer(%#x, %u)\n", target, framebuffer);
	}
	clear_now(e);                   /* (a clear put off is of what was drawn into until now) */
	if (target != GL_READ_FRAMEBUFFER && framebuffer != e->framebuffer) {
		chain_batch_end(e, "next framebuffer");       /* fix28 */
	}
	glBindFramebuffer(target, framebuffer);
	if (target == GL_READ_FRAMEBUFFER) {
		EAGL_LEAVE(e, 0x1508);
		return;                 /* (not what is drawn into) */
	}
	/*
	 * What is drawn into from here on is asked of the library, not kept by the framebuffer's
	 * name: CoreAnimation makes a framebuffer for every frame and the names do not come back,
	 * so there is no end of them (a table of 4096 was past its end six minutes into a tour,
	 * and from then on no frame was known to have been drawn into anything, or waited for).
	 */
	e->framebuffer = framebuffer;
	e->colour = 0;
	if (framebuffer != 0) {
		GLint kind = 0, name = 0;

		glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		    GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &kind);
		if (kind == GL_TEXTURE) {
			glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			    GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
			e->colour = (GLuint)name;
		}
	}
	EAGL_LEAVE(e, 0x1508);
}

static void
my_glFramebufferTexture2D(void *context, GLenum target, GLenum attachment, GLenum to, GLuint texture, GLint level)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1530);
	clear_now(e);
	if (attachment == GL_COLOR_ATTACHMENT0 && target != GL_READ_FRAMEBUFFER) {
		e->colour = texture;
	}
	if (eagl_tracing) {
		eagl_trace("glFramebufferTexture2D(%#x, %#x, %#x, %u, %d)\n", target, attachment, to, texture, level);
	}
	glFramebufferTexture2D(target, attachment, to, texture, level);
	EAGL_LEAVE(e, 0x1530);
}

static void
my_glDeleteFramebuffers(void *context, GLsizei n, const GLuint *framebuffers)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1510);
	clear_now(e);
	for (GLsizei i = 0; i < n; i++) {
		if (framebuffers[i] == e->framebuffer) {
			e->framebuffer = e->colour = 0;
		}
	}
	glDeleteFramebuffers(n, framebuffers);
	EAGL_LEAVE(e, 0x1510);
}

/* A private entry of iOS's library (CA::OGL::GLESContext::set_surface calls it); nobody else has it. */
static void
my_glFramebufferParameteriAPPLE(void *context, GLenum target, GLenum name, GLint value)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x2008);
	if (slot_calls[0x2008 / 8] <= 4) {
		say("redwood-gl: glFramebufferParameteriAPPLE(%#x, %#x, %d): nothing done\n", target, name, value);
	}
}

/* EXT_debug_marker: names for a debugger's list of calls. */
static void
my_glInsertEventMarkerEXT(void *context, GLsizei length, const GLchar *marker)
{
	(void)length;
	(void)marker;
	EAGL_ENTER(context, 0x1988);
}

static void
my_glPushGroupMarkerEXT(void *context, GLsizei length, const GLchar *marker)
{
	(void)length;
	(void)marker;
	EAGL_ENTER(context, 0x1990);
}

static void
my_glPopGroupMarkerEXT(void *context)
{
	EAGL_ENTER(context, 0x1998);
}

/*
 * CoreAnimation's shaders are in the first version of the shading language, with one thing of
 * Apple's own in them: sampler2DRect and texture2DRect(), a texture read at coordinates counted in
 * its pixels (what it shows of IOSurfaces is read so). The language has no such thing, and in
 * its first version no way to make one, since a shader cannot ask how big a texture is. In
 * version 3.00 it can. So every shader is handed on as a 3.00 one: the words of the first
 * version that 3.00 dropped are defined back, and texture2DRect() divides by textureSize().
 * (All of a program's shaders must be of one version, so all are treated alike.)
 */
/*
 * CoreAnimation's shaders say "lowp" and "mediump" for nearly everything, as shaders written for
 * Apple's GPUs do. On an Adreno mediump is a float of sixteen bits, eleven of them the number: a
 * place in a texture of 1024 rows worked out so is right to half a row, and the table CoreAnimation
 * looks a gradient's colours up in (32 x 1024, a cube of colour laid out flat; its fragment shader
 * with "c_st") then gives sixty-odd shades where it has thousands. The Weather widget's sky was
 * drawn in horizontal bands by that. Everything is computed in full precision instead (the two
 * words are defined away, in vertex shaders as well: a uniform must be the same in both).
 * Boot-arg glprecision=0: as the shaders say.
 */
static int full_precision = 1;
static const char all_highp[] =
    "#define lowp highp\n"
    "#define mediump highp\n";

static const char fragment_start[] =
    "#define varying in\n"
    "#define texture2D texture\n"
    "#define texture2DProj textureProj\n"
    "#define texture2DLod textureLod\n"
    "#define textureCube texture\n"
    "#define sampler2DRect sampler2D\n"
    "#define texture2DRect(s, c) texture(s, (c) / vec2(textureSize(s, 0)))\n"
    "highp vec4 redwood_data[1];\n"
    "#define gl_FragData redwood_data\n"
    "#define gl_FragColor redwood_data[0]\n";
/*
 * What a fragment shader of the first version writes to (gl_FragData), and with the extension a
 * GPU's driver offers and CoreAnimation then uses (EXT_shader_framebuffer_fetch) reads what is
 * there already from (gl_LastFragData), are in 3.00 one variable of the shader's own, declared
 * "out" or "inout". The shader's main() is given another name and called from one that reads
 * that variable before and writes it after.
 */
static const char fragment_plain[] =
    "layout(location = 0) out highp vec4 redwood_colour;\n"
    "#define main redwood_main\n"
    "#line 1\n";
static const char fragment_plain_end[] =
    "\n#undef main\n"
    "void main() { redwood_main(); redwood_colour = redwood_data[0]; }\n";
static const char fragment_fetch[] =
    "layout(location = 0) inout highp vec4 redwood_colour;\n"
    "highp vec4 redwood_last[1];\n"
    "#define gl_LastFragData redwood_last\n"
    "#define main redwood_main\n"
    "#line 1\n";
static const char fragment_fetch_end[] =
    "\n#undef main\n"
    "void main() { redwood_last[0] = redwood_colour; redwood_main(); redwood_colour = redwood_data[0]; }\n";
static const char vertex_start[] =
    "#define attribute in\n"
    "#define varying out\n"
    "#define texture2D texture\n"
    "#define texture2DLod textureLod\n"
    "#line 1\n";

static GLuint
my_glCreateShader(void *context, GLenum type)
{
	struct eagl *e = context;
	GLuint shader;

	EAGL_ENTER(e, 0x1298);
	shader = glCreateShader(type);
	e->fragment[shader % 256] = type == GL_FRAGMENT_SHADER;
	EAGL_LEAVE(e, 0x1298);
	return shader;
}

/*
 * CoreAnimation does not ask whether its shaders compiled. Here it is asked, and what the
 * compiler said is written down with the shader's text.
 */
static void
my_glShaderSource(void *context, GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths)
{
	struct eagl *e = context;
	bool fragment = e->fragment[shader % 256], fetch;
	const GLchar *parts[6] = { "#version 300 es\n", fragment ? fragment_start : vertex_start, "", NULL, "",
		                   full_precision ? all_highp : "" };
	size_t size = 1, extensions = 0;
	char *text, *line, *head;

	EAGL_ENTER(e, 0x12a0);
	for (GLsizei i = 0; i < count; i++) {
		size += lengths != NULL && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]);
	}
	if ((text = calloc(1, 2 * size + 64)) == NULL) {
		glShaderSource(shader, count, strings, lengths);
		return;
	}
	for (GLsizei i = 0; i < count; i++) {
		strncat(text, strings[i], lengths != NULL && lengths[i] >= 0 ? (size_t)lengths[i] : strlen(strings[i]));
	}
	/* "#extension" lines must stay ahead of everything that is not the preprocessor's: they move to the top */
	head = text + size;
	strcpy(head, parts[0]);
	for (line = text; (line = strstr(line, "#extension")) != NULL; line += 2) {
		size_t length = strcspn(line, "\n");

		strncat(head, line, length);
		strcat(head, "\n");
		line[0] = line[1] = '/';
		extensions++;
	}
	parts[0] = head;
	parts[3] = text;
	if (fragment) {
		fetch = strstr(text, "gl_LastFragData") != NULL;
		parts[2] = fetch ? fragment_fetch : fragment_plain;
		parts[4] = fetch ? fragment_fetch_end : fragment_plain_end;
	}
	free((void *)e->sources[shader % 256]);
	e->sources[shader % 256] = text;
	glShaderSource(shader, 6, (const GLchar *const[6]){ parts[0], parts[5], parts[1], parts[2], parts[3], parts[4] }, NULL);
	EAGL_LEAVE(e, 0x12a0);
}

static void
say_long(const char *what, const char *text)
{
	say("redwood-gl: %s:\n", what);
	for (size_t at = 0, length = strlen(text); at < length; at += 900) {
		write(gl_log_fd, text + at, length - at < 900 ? length - at : 900);
	}
	say("\n");
}

static void
my_glCompileShader(void *context, GLuint shader)
{
	struct eagl *e = context;
	GLint good = 0;
	char said[1024] = "";

	EAGL_ENTER(e, 0x12a8);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
	e->shaders++;
	if (!good) {
		glGetShaderInfoLog(shader, sizeof(said), NULL, said);
		say("redwood-gl: A SHADER DOES NOT COMPILE (shader %u): %s\n", shader, said);
		if (e->sources[shader % 256] != NULL) {
			say_long("its text", e->sources[shader % 256]);
		}
	} else if ((e->shaders <= 2 || all_shaders) && e->sources[shader % 256] != NULL) {
		say("redwood-gl: shader %u:\n", shader);
		say_long(all_shaders ? "a shader" : "the first shaders, for the record", e->sources[shader % 256]);
	}
	EAGL_LEAVE(e, 0x12a8);
}

static void
my_glLinkProgram(void *context, GLuint program)
{
	struct eagl *e = context;
	GLint good = 0;
	char said[1024] = "";

	EAGL_ENTER(e, 0x12c0);
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &good);
	e->programs++;
	if (!good) {
		glGetProgramInfoLog(program, sizeof(said), NULL, said);
		say("redwood-gl: A PROGRAM DOES NOT LINK (program %u): %s\n", program, said);
	} else {
		solid_note_program(program);    /* fix20 */
	}
	EAGL_LEAVE(e, 0x12c0);
}

/* iOS's library has one entry for deleting a program and deleting a shader. */
static void
my_glDeleteProgram(void *context, GLuint name)
{
	struct eagl *e = context;

	EAGL_ENTER(e, 0x1280);
	if (glIsProgram(name)) {
		glDeleteProgram(name);
	} else {
		glDeleteShader(name);
	}
	EAGL_LEAVE(e, 0x1280);
}

#define EAGL_GEN_TABLE
#include "eagl_gen.h"
#undef EAGL_GEN_TABLE

_Static_assert(EAGL_TABLE_SIZE <= SLOTS * 8, "the table has grown");

/* ---- EAGLContext ---------------------------------------------------------------------------------- */

static id
my_initWithAPI(id self, SEL selector, unsigned long api, id properties)
{
	struct eagl *e;
	unsigned place;

	(void)selector;
	(void)properties;
	for (place = 0; place < sizeof(contexts) / sizeof(contexts[0]) && contexts[place] != NULL; place++) {
	}
	if (api < 2 || api > 3 || place == sizeof(contexts) / sizeof(contexts[0]) || (e = calloc(1, sizeof(*e))) == NULL) {
		say("redwood-gl: no context of API %lu\n", api);
		return nil;
	}
	if ((e->gl = redwood_gl_create((int)api)) == NULL || !redwood_gl_make_current(e->gl)) {
		say("redwood-gl: %s gives no OpenGL ES %lu context\n", redwood_gl_library(), api);
		free(e);
		return nil;
	}
	current = e;
	e->object = self;
	e->api = api;
	e->table[0] = e;
	eagl_fill_table(e->table);
	contexts[place] = e;
	say("redwood-gl: an OpenGL ES %lu context for CoreAnimation, by %s: %s; %s; shaders %s\n", api, redwood_gl_library(),
	    (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER),
	    (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));
	return self;
}

static unsigned long
my_API(id self, SEL selector)
{
	struct eagl *e = context_of(self);

	(void)selector;
	return e ? e->api : 0;
}

/*
 * -[EAGLContext sharegroup]. CoreAnimation never asks for it, but CoreImage does: a CIContext made
 * over an EAGLContext goes +[CIContext contextWithEAGLContext:] -> internalContextWithEAGLContext:
 * -> CI::GLContext::GLContext -> wrapEAGLContextCreate -> -[EAGLContext sharegroup], and iOS's own
 * accessor reads ivars of an EAGLContext that my_initWithAPI never filled in (it keeps its state in
 * `struct eagl` beside the object and does not call through to Apple's init). On the phone that
 * crashed in -[EAGLContext sharegroup]+4 touching address 0x8. Nothing here shares a context with
 * anybody, so the honest answer is none; what CoreImage then does is the next thing to find out.
 */
static id
my_sharegroup(id self, SEL selector)
{
	static int said;

	(void)self;
	(void)selector;
	if (!said) {
		said = 1;
		say("redwood-gl: -sharegroup asked for: none (nothing here shares a context)\n");
	}
	return nil;
}

static unsigned long
my_setParameter(id self, SEL selector, unsigned parameter, const int32_t *values)
{
	(void)self;
	(void)selector;
	say("redwood-gl: -setParameter:%#x to:%d: noted\n", parameter, values ? values[0] : 0);
	return 0;
}

static void *
my_getMacroContextPrivate(id self, SEL selector)
{
	struct eagl *e = context_of(self);

	(void)selector;
	return e ? e->table : NULL;
}

/* (the types are the method's own: the last three arrive on the stack, where sizes matter) */
static BOOL
my_texImageIOSurface(id self, SEL selector, IOSurfaceRef surface, unsigned long target, unsigned long internal,
    GLsizei width, GLsizei height, unsigned long format, unsigned long type, uint32_t plane, BOOL invert)
{
	static unsigned shown;
	struct eagl *e = context_of(self);
	struct image *image;
	GLint texture = 0;
	uint64_t began;

	(void)selector;
	if (e == NULL || surface == NULL) {
		return NO;
	}
	eagl_enter(e, 0);
	clear_now(e);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	if (target != GL_TEXTURE_2D || texture == 0 || (image = image_new(e, (GLuint)texture, surface)) == NULL) {
		say("redwood-gl: -texImageIOSurface: target %#lx, texture %d: not done\n", target, texture);
		return NO;
	}
	image->to = (GLenum)target;
	image->internal = (GLenum)internal;
	image->format = (GLenum)format;
	image->type = (GLenum)type;
	image->plane = plane;
	image->invert = invert;
	image->width = width;
	image->height = height;
	note_format(invert ? "IOSurface shown, inverted" : "IOSurface shown", image->internal, image->format, image->type, width,
	    height);
	if (shown++ < 24) {
		say("redwood-gl: -texImageIOSurface: surface %u ('%.4s' %zu x %zu, %zu planes) as texture %d: %d x %d, plane %u%s\n",
		    IOSurfaceGetID(surface), (const char *)&(uint32_t){ __builtin_bswap32(IOSurfaceGetPixelFormat(surface)) },
		    IOSurfaceGetWidth(surface), IOSurfaceGetHeight(surface), IOSurfaceGetPlaneCount(surface), texture, width,
		    height, plane, invert ? ", inverted" : "");
	}
	image->wrapped = IOSurfaceGetPixelFormat(surface) == 0;
	began = now_us();
	if (!surface_shared(e, image)) {
		surface_changed(e, image);              /* (what it adds up to now) */
		surface_to_texture(e, image);
	}
	e->attaching += now_us() - began;
	eagl_leave(e, 0x970);
	return YES;
}

/* (the "image" is the target, GL_TEXTURE_2D, and means the texture bound to it) */
static BOOL
my_attachImage(id self, SEL selector, unsigned long target, IOSurfaceRef surface, BOOL inverted)
{
	struct eagl *e = context_of(self);
	static unsigned attached;
	struct image *image;
	GLint texture = 0;
	uint32_t pixels;
	uint64_t began;

	(void)selector;
	if (e == NULL || surface == NULL) {
		return NO;
	}
	eagl_enter(e, 0);
	clear_now(e);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
	pixels = IOSurfaceGetPixelFormat(surface);
	/*
	 * ios-sweet (2026-11-26): wide-colour targets. CoreAnimation draws some layers offscreen into 'b3a8' (BGRA10_XR:
	 * 30-bit colour and 8-bit opacity in two planes) and 'w30r' (BGR10_XR) surfaces, then shows them from the same
	 * texture. They were refused here ("not done"), every draw into them failed (glDrawElements 0x506, 326 of them in
	 * round aj) and what they hold was missing on screen (Control Center's toggles had no glyphs, the home screen no
	 * wallpaper). The texture is given storage of its own in 8-bit RGBA instead: what CoreAnimation draws into it, it
	 * finds there when it draws with it. Nothing is copied into the surface (a reader of the surface itself sees what
	 * it held before) and colours beyond sRGB are clamped. Off with glwide=0 in /var/sweet/glargs.
	 */
	if (wide_targets && target == GL_TEXTURE_2D && texture != 0 && (pixels == 0x62336138 || pixels == 0x77333072) &&
	    (image = image_new(e, (GLuint)texture, surface)) != NULL) {
		static unsigned wide_said;

		image->target = true;
		image->private_target = true;
		image->to = GL_TEXTURE_2D;
		image->invert = inverted;
		image->width = (GLsizei)IOSurfaceGetWidth(surface);
		image->height = (GLsizei)IOSurfaceGetHeight(surface);
		image->internal = image->format = GL_RGBA;
		image->type = GL_UNSIGNED_BYTE;
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image->width, image->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		if (wide_said++ < 8) {
			say("redwood-gl: -attachImage: texture %d is IOSurface %u ('%.4s' %d x %d): drawn into a texture of ours "
			    "(8-bit RGBA), not copied back\n", texture, IOSurfaceGetID(surface),
			    (const char *)&(uint32_t){ __builtin_bswap32(pixels) }, image->width, image->height);
		}
		eagl_leave(e, 0x970);
		return YES;
	}
	if (target != GL_TEXTURE_2D || texture == 0 || (pixels != 'BGRA' && pixels != 0) ||
	    IOSurfaceGetBytesPerElement(surface) != 4 || IOSurfaceGetPlaneCount(surface) != 0 ||
	    (image = image_new(e, (GLuint)texture, surface)) == NULL) {
		say("redwood-gl: -attachImage: target %#lx, texture %d, an IOSurface of '%.4s': not done\n", target, texture,
		    (const char *)&(uint32_t){ __builtin_bswap32(pixels) });
		return NO;
	}
	image->target = true;
	image->to = GL_TEXTURE_2D;
	image->invert = inverted;
	image->width = (GLsizei)IOSurfaceGetWidth(surface);
	image->height = (GLsizei)IOSurfaceGetHeight(surface);
	image->internal = image->format = GL_BGRA;
	image->type = GL_UNSIGNED_BYTE;
	/*
	 * A surface with no pixel format is memory CoreAnimation has made a surface around: a
	 * picture to be shown, as an application has drawn it. Those that come this way are mostly
	 * the signs applications draw to be tinted -- black, so nothing but opacity -- and their
	 * memory is opacity first, then blue, green, red (seen: the first byte of every four is all
	 * there is in the black ones, and the one sign with colours in it, blue in the software
	 * renderer's picture, comes out orange if red is taken to follow the opacity). Read
	 * blue-first, like the surfaces that are drawn into, the black ones have no opacity at all
	 * and are not seen. iOS's library has the order from the surface; here it is taken from
	 * there being no pixel format.
	 */
	image->wrapped = image->alpha_first = pixels == 0;
	note_format("IOSurface attached", GL_BGRA, GL_BGRA, GL_UNSIGNED_BYTE, image->width, image->height);
	/*
	 * What is attached is as often read as drawn into (a picture CoreAnimation has made a surface
	 * around, to be shown): a texture that is not the surface's memory starts with what the surface holds.
	 */
	began = now_us();
	if (surface_mirrored(e, image) || !surface_shared(e, image)) {
		surface_changed(e, image);              /* (what it adds up to now) */
		surface_to_texture(e, image);
	} else if (gpu_only_on && pixels == 'BGRA') {
		/*
		 * fix14: a 'BGRA' surface CoreAnimation draws into is the GPU's alone (the display's two, its offscreen
		 * pictures): the GPU driver's shim stops cleaning it from the processor's caches before every frame (a
		 * quarter of the render thread's time in fix13's profile). glgpuonly=0: cleaned as before.
		 */
		static void (*gpu_only)(void *);
		static bool looked;

		if (!looked) {
			looked = true;
			gpu_only = (void (*)(void *))dlsym(RTLD_DEFAULT, "sweet_drm_host_gpu_only");
		}
		if (gpu_only != NULL) {
			gpu_only(IOSurfaceGetBaseAddress(surface));
		}
	}
	e->attaching += now_us() - began;
	if (attached++ < 24) {
		say("redwood-gl: -attachImage: texture %d is IOSurface %u ('%.4s' %d x %d, %zu bytes a row)%s%s\n", texture,
		    IOSurfaceGetID(surface), (const char *)&(uint32_t){ __builtin_bswap32(pixels) }, image->width, image->height,
		    IOSurfaceGetBytesPerRow(surface), inverted ? ", drawn inverted" : "", image->shared ? ": its memory" :
		    image->mirror != 0 ? ": a texture, copied into its memory by the GPU" : ": a copy");
	}
	eagl_leave(e, 0x970);
	return YES;
}

static void
my_dealloc(id self, SEL selector)
{
	struct objc_super super = { self, class_getSuperclass(objc_getClass("EAGLContext")) };
	struct eagl *e = context_of(self);

	if (e != NULL) {
		say("redwood-gl: the context goes\n");
		summary(e);
		for (unsigned i = 0; i < sizeof(contexts) / sizeof(contexts[0]); i++) {
			if (contexts[i] == e) {
				contexts[i] = NULL;
			}
		}
		if (current == e) {
			redwood_gl_make_current(NULL);
			current = NULL;
		}
		redwood_gl_destroy(e->gl);
		free(e);
	}
	((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&super, selector);
}

/* Does the display's driver wait for the GPU before it shows a surface (iokit/Kernel/MiniIOMobileFramebuffer.cpp)? */
static bool
display_waits(void)
{
	io_service_t display = IOServiceGetMatchingService(0, IOServiceMatching("IOMobileFramebuffer"));
	CFTypeRef says;
	bool waits;

	if (display == 0) {
		return false;
	}
	says = IORegistryEntryCreateCFProperty(display, CFSTR("RedwoodWaitsForGPU"), kCFAllocatorDefault, 0);
	waits = says == kCFBooleanTrue;
	if (says != NULL) {
		CFRelease(says);
	}
	IOObjectRelease(display);
	return waits;
}

/*
 * ios-sweet (round z, 2026-11-26): the window server on our OpenGL ES died three times in a row, SIGSEGV in
 * _platform_memmove at address 0x30, called from QuartzCore, right after its first shaders (round y). This writes
 * down, before the signal goes on to kill it: the registers memmove was given (x0 dst, x1 src, x2 length), where
 * the pc and the callers are (image + offset, by dladdr and the frame pointers, as HakiOS's say_the_fault does),
 * and the last OpenGL ES calls CoreAnimation made through us, the one in progress first if any.
 */
#include <dlfcn.h>
#include <signal.h>
#include <sys/ucontext.h>

static void
where_is(const char *what, uintptr_t address)
{
	Dl_info d;

	if (address != 0 && dladdr((const void *)address, &d) != 0 && d.dli_fname != NULL) {
		const char *base = strrchr(d.dli_fname, '/');
		say("redwood-gl:   %s %#lx = %s+%#lx (%s+%#lx)\n", what, address, base ? base + 1 : d.dli_fname,
		    address - (uintptr_t)d.dli_fbase, d.dli_sname ? d.dli_sname : "?",
		    d.dli_saddr ? address - (uintptr_t)d.dli_saddr : 0);
	} else {
		say("redwood-gl:   %s %#lx\n", what, address);
	}
}

static void
crash_recorder(int signal_number, siginfo_t *info, void *context_in)
{
	ucontext_t *uc = context_in;
	char line[600];
	size_t used = 0;

	say("redwood-gl: CRASH signal %d at %p%s%s\n", signal_number, info ? info->si_addr : NULL,
	    in_call ? ", inside our call " : "", in_call ? eagl_slot_name(in_call) : "");
	if (uc != NULL && uc->uc_mcontext != NULL) {
		uintptr_t fp = (uintptr_t)uc->uc_mcontext->__ss.__fp;

		say("redwood-gl:   x0 %#llx x1 %#llx x2 %#llx x3 %#llx x8 %#llx x19 %#llx x20 %#llx x21 %#llx x22 %#llx\n",
		    uc->uc_mcontext->__ss.__x[0], uc->uc_mcontext->__ss.__x[1], uc->uc_mcontext->__ss.__x[2],
		    uc->uc_mcontext->__ss.__x[3], uc->uc_mcontext->__ss.__x[8], uc->uc_mcontext->__ss.__x[19],
		    uc->uc_mcontext->__ss.__x[20], uc->uc_mcontext->__ss.__x[21], uc->uc_mcontext->__ss.__x[22]);
		where_is("pc", (uintptr_t)uc->uc_mcontext->__ss.__pc);
		where_is("lr", (uintptr_t)uc->uc_mcontext->__ss.__lr);
		for (unsigned i = 0; i < 12 && fp != 0 && (fp & 7) == 0; i++) {
			uintptr_t next = ((uintptr_t *)fp)[0], ret = ((uintptr_t *)fp)[1];
			char what[16];

			if (ret == 0) {
				break;
			}
			snprintf(what, sizeof(what), "#%u", i);
			where_is(what, ret & 0x0000000fffffffffULL);
			fp = next > fp ? next : 0;
		}
	}
	for (unsigned i = 0; i < 32 && recent_at > i; i++) {
		unsigned offset = recent_calls[(recent_at - 1 - i) % 32];
		used += (size_t)snprintf(line + used, sizeof(line) - used, " %s", eagl_slot_name(offset));
		if (used >= sizeof(line) - 1) {
			break;
		}
	}
	say("redwood-gl:   the last calls, newest first:%s\n", line);
	signal(signal_number, SIG_DFL);
	raise(signal_number);
}

/* ios-sweet: more "boot-args" for this library from a file, so a run needs no new payload */
static void
more_arguments(char *arguments, size_t size)
{
	int fd = open("/var/sweet/glargs", O_RDONLY);
	size_t used = strlen(arguments);
	ssize_t n;

	if (fd < 0 || used + 2 >= size) {
		if (fd >= 0) {
			close(fd);
		}
		return;
	}
	arguments[used++] = ' ';
	n = read(fd, arguments + used, size - used - 1);
	close(fd);
	arguments[used + (n > 0 ? (size_t)n : 0)] = 0;
	for (char *c = arguments + used; *c; c++) {
		if (*c == '\n' || *c == '\t') {
			*c = ' ';
		}
	}
	if (n > 0) {
		say("redwood-gl: arguments from /var/sweet/glargs:%s\n", arguments + used - 1);
	}
}

__attribute__((constructor)) static void
install(void)
{
	static const struct {
		const char *name;
		IMP ours;
	} methods[] = {
		{ "initWithAPI:properties:", (IMP)my_initWithAPI },
		{ "API", (IMP)my_API },
		{ "sharegroup", (IMP)my_sharegroup },
		{ "setParameter:to:", (IMP)my_setParameter },
		{ "getMacroContextPrivate", (IMP)my_getMacroContextPrivate },
		{ "texImageIOSurface:target:internalFormat:width:height:format:type:plane:invert:", (IMP)my_texImageIOSurface },
		{ "attachImage:toCoreSurface:invertedRender:", (IMP)my_attachImage },
		{ "dealloc", (IMP)my_dealloc },
	};
	Class class;
	unsigned replaced = 0;
	char arguments[2048] = "";
	size_t size = 1024;
	const char *argument;

	/* ios-sweet: the log file, and OpenGLES.framework loaded if QuartzCore has not brought it in yet */
	{
		int fd = open("/var/tmp/sweetgl.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (fd >= 0) {
			gl_log_fd = fd;
		}
	}
	if (objc_getClass("EAGLContext") == NULL) {
		extern void *dlopen(const char *, int);
		(void)dlopen("/System/Library/Frameworks/OpenGLES.framework/OpenGLES", 1);
	}
	class = objc_getClass("EAGLContext");
	/* the kernel's boot-args are where a run is told things */
	/*
	 * ios-sweet (round z+1): the GPU shim keeps this process's imported pages coherent itself (kernel mode 3, as
	 * the Metal driver does since 0151): the kernel stops cleaning all of them around every SUBMIT, the cost that
	 * was 60% of the window server's time in round z. /var/sweet/gl-kernel-clean: the kernel keeps doing it.
	 */
	/*
	 * ios-sweet: no deep (wide colour) framebuffers for CoreAnimation: round z, every draw into a 'b3a8' or 'w30r'
	 * surface was refused ("-attachImage: ... an IOSurface of 'b3a8': not done", then glDrawElements 0x506), so
	 * what those layers hold was never drawn. pixel3-ios (same 20H392) turns it off the same way.
	 */
	CFPreferencesSetAppValue(CFSTR("CAEnableDeepFramebuffer"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
	say("redwood-gl: CAEnableDeepFramebuffer = NO\n");
	if (access("/var/sweet/gl-kernel-clean", F_OK) != 0) {
		setenv("SWEET_GL_SELF_COHERENT", "1", 1);
		sweet_frame_mark = (void (*)(void))dlsym(RTLD_DEFAULT, "sweet_drm_frame_mark");
		say("redwood-gl: imported pages kept coherent here, not by the kernel (frame mark %s)\n",
		    sweet_frame_mark != NULL ? "found" : "MISSING");
		if (sweet_frame_mark == NULL) {
			unsetenv("SWEET_GL_SELF_COHERENT");
		}
	}
	{
		struct sigaction action;

		memset(&action, 0, sizeof(action));
		action.sa_sigaction = crash_recorder;
		action.sa_flags = SA_SIGINFO | SA_RESETHAND;
		sigaction(SIGSEGV, &action, NULL);
		sigaction(SIGBUS, &action, NULL);
	}
	if (sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) == 0) {
		more_arguments(arguments, sizeof(arguments));
		if ((argument = strstr(arguments, "gltrace=")) != NULL) {
			trace_last = trace_first = (unsigned)strtoul(argument + 8, (char **)&argument, 10);
			if (*argument == '-') {
				trace_last = (unsigned)strtoul(argument + 1, NULL, 10);
			}
		}
		if ((argument = strstr(arguments, "gltrace_at=")) != NULL) {
			trace_at = now_us() + strtoull(argument + 11, NULL, 10) * 1000000;
		}
		if ((argument = strstr(arguments, "gltrace_draws=")) != NULL) {
			trace_draws = (unsigned)strtoul(argument + 14, NULL, 10);
		}
		if ((argument = strstr(arguments, "gltrace_function=")) != NULL) {
			trace_function = (int)strtoul(argument + 17, (char **)&argument, 10);
			trace_function_after = *argument == ',' ? (int)strtoul(argument + 1, NULL, 10) : 1;
		}
		if ((argument = strstr(arguments, "gltrace_frames=")) != NULL) {
			trace_frames = (unsigned)strtoul(argument + 15, NULL, 10);
		}
		trace_lit = strstr(arguments, "gltrace_lit=1") != NULL;
		trace_look = strstr(arguments, "gltrace_look=1") != NULL;
		trace_shot = strstr(arguments, "gltrace_shot=1") != NULL;
		gpu_only_on = strstr(arguments, "glgpuonly=0") == NULL;
		solid_on = strstr(arguments, "glsolid=0") == NULL;
		scissor_fit_on = strstr(arguments, "glscissorfit=0") == NULL;
		if ((argument = strstr(arguments, "glshot_every=")) != NULL) {
			shot_every = strtoull(argument + 13, NULL, 10) * 1000000ull;
			shot_next = now_us() + 60000000ull;
			if ((argument = strstr(arguments, "glshot_draws=")) != NULL) {
				shot_draws = (unsigned)strtoul(argument + 13, NULL, 10);
			}
			if ((argument = strstr(arguments, "glshot_from=")) != NULL) {
				shot_next = now_us() + strtoull(argument + 12, NULL, 10) * 1000000ull;
			}
		}
		trace_shaders = strstr(arguments, "gltrace_shaders=1") != NULL;
		function_numbers = strstr(arguments, "glnumbers=1") != NULL;
		trace_uniforms_on = strstr(arguments, "gltrace_uniforms=1") != NULL;
		if ((argument = strstr(arguments, "gltrace_corners=")) != NULL) {
			trace_corners = (GLsizei)strtol(argument + 16, NULL, 10);
		}
		fetch_offered = strstr(arguments, "glfetch=0") == NULL;
		group_vibrant_on = strstr(arguments, "glgroup=0") == NULL;
		if ((argument = strstr(arguments, "gltrace_place=")) != NULL) {
			char *end = (char *)argument + 14;

			for (unsigned i = 0; i < 4; i++) {
				trace_place[i] = strtof(end, &end);
				end += *end == ',';
			}
			trace_placed = 1;
		}
		all_shaders = strstr(arguments, "glshaders=1") != NULL;
		census_on = strstr(arguments, "glcensus=1") != NULL;
		vcm_plain_on = strstr(arguments, "glvcmplain=1") != NULL;
		frame_lines = strstr(arguments, "glframes=1") != NULL;
		frame_stats = strstr(arguments, "glstats=1") != NULL;
		chain_watch_on = strstr(arguments, "glchain=1") != NULL;
		if ((argument = strstr(arguments, "glbench=")) != NULL) {
			bench_times = (unsigned)strtoul(argument + 8, NULL, 10);
		}
		latency_lines = strstr(arguments, "touch_lat=1") != NULL;
		cause_on = strstr(arguments, "glcause=1") != NULL;
		if ((argument = strstr(arguments, "glslow=")) != NULL) {
			slow_calls_us = strtoull(argument + 7, NULL, 10);
		}
		full_precision = strstr(arguments, "glprecision=0") == NULL;
		vblur_on = strstr(arguments, "vblur=0") != NULL ? 0 : strstr(arguments, "vblur=2") != NULL ? 2 : 1;
		if ((argument = strstr(arguments, "glplain=")) != NULL) {
			plain_draws = (int)strtoul(argument + 8, NULL, 10);
		}
		if ((argument = strstr(arguments, "glskip=")) != NULL) {
			const char *at = argument + 7;

			while (skipping < sizeof(skipped) / sizeof(skipped[0])) {
				skipped[skipping++] = (GLuint)strtoul(at, NULL, 10);
				if ((at = strchr(at, ',')) == NULL) {
					break;
				}
				at++;
			}
		}
		if ((argument = strstr(arguments, "glshow=")) != NULL) {
			if (strchr(argument + 7, 'x') != NULL && strchr(argument + 7, 'x') < argument + 7 + strcspn(argument + 7, " ")) {
				shown_wanted[0] = (GLint)strtol(argument + 7, NULL, 10);
				shown_wanted[1] = (GLint)strtol(strchr(argument + 7, 'x') + 1, NULL, 10);
				shown_texture = 1;              /* (that there is one to show at all) */
			} else {
				shown_texture = (GLuint)strtoul(argument + 7, NULL, 10);
			}
			if ((argument = strstr(arguments, "glshow_part=")) != NULL) {
				shown_part[0] = (GLint)strtol(argument + 12, NULL, 10);
				shown_part[1] = strchr(argument + 12, ',') != NULL ?
				    (GLint)strtol(strchr(argument + 12, ',') + 1, NULL, 10) : shown_part[0];
			}
			if ((argument = strstr(arguments, "glshow_zoom=")) != NULL) {
				shown_zoom = (GLint)strtol(argument + 12, NULL, 10);
				shown_zoom = shown_zoom < 1 ? 1 : shown_zoom;
			}
		}
		share_surfaces = strstr(arguments, "glcopy=1") == NULL;
		blit_targets = strstr(arguments, "glblit=0") == NULL;
		line_quads_on = strstr(arguments, "gllinequads=0") == NULL;     /* fix38 */
		span_mask_on = strstr(arguments, "glspanmask=0") == NULL;       /* fix39 */
		wide_targets = strstr(arguments, "glwide=0") == NULL;
		all_sums = strstr(arguments, "glsums=1") != NULL;
		sync_frames = strstr(arguments, "glsync=0") == NULL;
		if (strstr(arguments, "glwait=0") != NULL || (strstr(arguments, "glwait=1") == NULL && display_waits())) {
			wait_for_frames = 0;
		}
		say("redwood-gl: a frame is waited for %s\n", wait_for_frames ? "here, before it is handed to the display" :
		    "by the display's driver, not here");
		for (argument = arguments; (argument = strstr(argument, "glenv=")) != NULL; argument += 6) {
			char setting[128];
			size_t length = strcspn(argument + 6, " ");
			char *value;

			if (length < sizeof(setting)) {
				memcpy(setting, argument + 6, length);
				setting[length] = 0;
				if ((value = strchr(setting, '=')) != NULL) {
					*value = 0;
					setenv(setting, value + 1, 1);
					say("redwood-gl: in the environment: %s=%s\n", setting, value + 1);
				}
			}
		}
	}

	if (class == Nil) {
		say("redwood-gl: this program has no EAGLContext: nothing to do\n");
		return;
	}
	for (unsigned i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {
		SEL selector = sel_registerName(methods[i].name);
		Method method = class_getInstanceMethod(class, selector);

		if (method == NULL) {
			say("redwood-gl: EAGLContext has no -%s\n", methods[i].name);
			continue;
		}
		say("redwood-gl: -[EAGLContext %s] (%s) replaced\n", methods[i].name, method_getTypeEncoding(method));
		if (method == class_getInstanceMethod(class_getSuperclass(class), selector)) {
			/* inherited: the class gets one of its own, the one it inherits is everybody's */
			class_addMethod(class, selector, methods[i].ours, method_getTypeEncoding(method));
		} else {
			method_setImplementation(method, methods[i].ours);
		}
		replaced++;
	}
	say("redwood-gl: %u of %zu methods of EAGLContext are ours; OpenGL ES by %s\n", replaced,
	    sizeof(methods) / sizeof(methods[0]), redwood_gl_library());
}
