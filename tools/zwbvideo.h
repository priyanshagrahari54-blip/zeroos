/* zwbvideo.h — <video>/<audio> playback through DirectShow (win32).
 * Uses the decoders built into Windows 7 (H.264/AAC). */
#ifndef ZWBVIDEO_H
#define ZWBVIDEO_H

/* Load quartz.dll/ole32 entry points.  0 = ok, <0 = unavailable. */
int zwb_video_init(void);

/* Play `url` (http(s) URL or local path) with its video window placed at
 * (x,y,w,h) inside `hwnd`.  Clicking the same url again stops playback.
 * Returns 0 playing, 1 stopped, <0 error. */
int zwb_video_play(const char *url, void *hwnd, int x, int y, int w, int h);

void zwb_video_stop(void);
int zwb_video_playing(void);

#endif
