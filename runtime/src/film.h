/* film.c: a film on the screen */
#ifndef FILM_H
#define FILM_H
#include <stdint.h>
typedef struct { int gen; uint32_t tick; double t; } film_clock_t;
void film_given(int w, int h, double fps);
void film_seen(void);
int film_covers(void);
int film_present(uint64_t now, int target);
void film_tick(void);
int64_t film_time(film_clock_t *f, int64_t wall, int gen, double rate, double fps);
#endif
