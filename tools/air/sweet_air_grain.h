/*
 * air61 (ios-sweet): the backdrop of the whole screen copied at full size once its blur has gone (sweet_air_grain.c says why and
 * how). Called by air_metal.c (tools/air/patch-air.py, air61_mesa).
 */
#ifndef SWEET_AIR_GRAIN_H
#define SWEET_AIR_GRAIN_H

/* a texture is being made, on the thread that asked for it: the first look for CoreAnimation's Metal context */
void sweet_air61_look(unsigned width, unsigned height);
/* one draw into the picture `target` (an address or a number, one for each) of a pipeline named `label` (CoreAnimation's name, or
 * NULL), sampling these */
void sweet_air61_draw(const void *target, unsigned width, unsigned height, const void *const *sampled, unsigned count,
                      const char *label);
/* the command buffer's draws are all in */
void sweet_air61_sent(void);

#endif
