#ifndef SCROBBLER_H
#define SCROBBLER_H

#include "library.h"

void scrobbler_init(const char *eboot_argv0);
void scrobbler_on_track_start(const Track *t, const Record *r);
void scrobbler_update(float dt);
void scrobbler_on_track_finish(void);
void scrobbler_flush(void);

#endif
