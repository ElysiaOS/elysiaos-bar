#ifndef SNI_WATCH_H
#define SNI_WATCH_H

#include <gio/gio.h>

typedef struct SNIWatcher SNIWatcher;

// Create a new SNI watcher instance
SNIWatcher *sni_watcher_new(void);

// Start the SNI watcher
int sni_watcher_start(SNIWatcher *watcher);

// Free the SNI watcher
void sni_watcher_free(SNIWatcher *watcher);

#endif // SNI_WATCH_H




