/*
 * pacetest: kernel 0243 (iokit/Kernel/arm/SweetFramebufferPace.h, in xnu27/lamu.patch) with a window server, a GPU and a panel played in numbers, and
 * the presenter thread as SweetFramebufferLamu.h has it: one picture at a time, the panel's refresh 16.7 ms, a flip takes until 5.7 ms after a frame done.
 *
 *   cc -O2 -Wall -I TREE/iokit/Kernel/arm pacetest.c -o pacetest && ./pacetest
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "SweetFramebufferPace.h"

#define PERIOD 16667u           /* microseconds, as everything here */
#define EARLY 5700u
#define PLACES 3                /* a picture is drawn into one of these, and keeps it until a later one is on the panel */
#define STEP 50u
#define N 6000                  /* pictures of a run */

static uint32_t seed;
static uint32_t rnd(uint32_t most) { seed = seed * 1103515245u + 12345u; return most ? (seed >> 8) % most : 0; }

struct load { const char *what; uint32_t cpu, cpuMore, gpu, gpuMore, spikes, spike; };

/* one run: returns the sums; MODE as the boot-arg's 0 or 1 */
static struct sweet_pace_sum run(const struct load *l, int mode, double *fps)
{
	static uint64_t swapped[N + 8], ready[N + 8];
	struct sweet_pacer p = { .mode = mode, .on = mode == 1 };
	struct refreshes r;
	uint64_t cpuEnd = 0, gpuFree = 0, until = 0, frameDone = 0, frame = 0;
	int making = 0, newest = 0, shown = 0, picked = 0, pictures = 0;        /* pictures count from 1; 0: none */
	enum { LOOKS, WAITS_GPU, WAITS_TURN, WAITS_PANEL } presenter = LOOKS;
	bool seen = false;
	seed = 7;
	for (uint64_t t = PERIOD; newest < N; t += STEP) {
		if (t % PERIOD < STEP)
			frame = t;                      /* a frame done */
		/* the window server: begins at a refresh, hands over when its work is done and there is a place to draw into */
		if (!making && frame == t) {
			making = newest + 1;
			cpuEnd = t + l->cpu + rnd(l->cpuMore);
		}
		if (making && t >= cpuEnd && making - (shown ? shown : 1) < PLACES) {
			swapped[making] = t;
			gpuFree = (gpuFree > t ? gpuFree : t) + l->gpu + rnd(l->gpuMore) + (l->spikes && rnd(l->spikes) == 0 ? l->spike : 0);
			ready[making] = gpuFree;
			newest = making;
			making = 0;
		}
		/* the presenter */
		if (presenter == LOOKS && newest > shown) {
			picked = p.on && newest - 1 > shown ? newest - 1 : newest;
			seen = t < ready[picked];
			presenter = WAITS_GPU;
		}
		if (presenter == WAITS_GPU && t >= ready[picked]) {
			if (!p.on && t >= ready[newest])
				picked = newest;
			sweetPaceRefreshes(&p, &r, frameDone ? frameDone : frame, PERIOD, EARLY);
			until = p.on ? sweetPaceDue(&p, &r, swapped[picked], t, seen, 300, EARLY) - 1000 : t;
			presenter = WAITS_TURN;
		}
		if (presenter == WAITS_TURN && t >= until)
			presenter = WAITS_PANEL;
		if (presenter == WAITS_PANEL && t - frame <= EARLY && frame > frameDone) {
			const uint32_t left = shown ? (uint32_t)(picked - shown - 1) : 0;
			frameDone = frame;
			sweetPaceRefreshes(&p, &r, frameDone, PERIOD, EARLY);
			sweetPaceShown(&p, &r, swapped[picked], frame, EARLY, left);
			shown = picked;
			pictures++;
			presenter = LOOKS;
		}
	}
	*fps = pictures * 1e6 / (double)frame;
	return p.now;
}

int main(void)
{
	static const struct load loads[] = {
		{ "light: 3-6 ms CPU, 4-6 ms GPU", 3000, 3000, 4000, 2000, 0, 0 },
		{ "the phone's home, fifth package: 5-10 CPU, 6-12 GPU", 5000, 5000, 6000, 6000, 0, 0 },
		{ "glass: 5-10 CPU, 10-18 GPU", 5000, 5000, 10000, 8000, 0, 0 },
		{ "now and then a slow one: 5-8 CPU, 7-9 GPU, one in 12 +14", 5000, 3000, 7000, 2000, 12, 14000 },
		{ "too much: 5-10 CPU, 17-22 GPU", 5000, 5000, 17000, 5000, 0, 0 },
		{ "CPU late: 8-22 CPU, 6-8 GPU", 8000, 14000, 6000, 2000, 0, 0 },
	};
	for (unsigned i = 0; i < sizeof(loads) / sizeof(loads[0]); i++) {
		for (int mode = 0; mode < 2; mode++) {
			double fps;
			struct sweet_pace_sum s = run(&loads[i], mode, &fps);
			printf("%-60s %s: %4.1f of 100 steps uneven, %4.1f left out, %4.1f refreshes too long, %5.1f ms from swap to panel, %4.1f a second\n", loads[i].what,
			    mode ? "paced" : "as now", 100.0 * s.uneven / s.steps, 100.0 * s.lost / s.steps, 100.0 * s.longer / s.steps, s.behind / 1000.0 / s.steps, fps);
		}
	}
	/* the trial: a presenter that gets worse with it leaves it, one that gets better keeps it */
	for (int good = 0; good < 2; good++) {
		struct sweet_pacer p = { .mode = 2, .on = true };
		struct sweet_pace_sum last;
		bool was;
		int windows = 0;
		while (!p.decided && windows < 100) {
			p.now.steps = 200;
			p.now.uneven = p.on == (bool)good ? 10 : 60;
			sweetPaceWindow(&p, &last, &was);
			windows++;
		}
		printf("trial, %s: after %d windows %s\n", good ? "better with it" : "worse with it", windows, p.on ? "on" : "off");
		if (p.on != (bool)good || windows != 12)
			return 1;
	}
	return 0;
}
