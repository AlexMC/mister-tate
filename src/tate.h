// Upright vertical games on a horizontal 15 kHz CRT over direct video, for unmodified cores. See README.md.
#ifndef TATE_H
#define TATE_H
void tate_init(const char *rbf);   // end of user_io_init(): starts for a vertical game over direct video
void tate_poll(void);   // every main loop: applies what only Main's thread may do, control file, statistics
void tate_stop(void);   // before the core is replaced: joins the threads; idempotent
int tate_running(void);
void tate_filter(short (*phases)[4], int count); // smooth horizontal stretch for the scaler's default filter
#endif
