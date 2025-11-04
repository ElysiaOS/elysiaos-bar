#ifndef TRAY_APPS_H
#define TRAY_APPS_H

#include <gtk/gtk.h>
#include <glib.h>

// Initialize the tray apps system
// container: GTK container where tray icons will be added
// Returns: TRUE on success, FALSE on failure
gboolean tray_apps_init(GtkWidget* container);

// Shutdown the tray apps system and clean up resources
void tray_apps_shutdown(void);

// Check if the tray apps system is initialized
// Returns: TRUE if initialized, FALSE otherwise
gboolean tray_apps_is_initialized(void);

// Check if SNI (Status Notifier Item) support is available
// Returns: TRUE if SNI is available, FALSE otherwise
gboolean tray_apps_has_sni_support(void);

// Get the number of active tray items
// Returns: Number of tray items currently displayed
int tray_apps_get_count(void);

// Get the container widget used for tray icons
// Returns: The container widget, or NULL if not initialized
GtkWidget* tray_apps_get_container(void);

// Get tray item information by index
// index: Zero-based index of the tray item
// Returns: The requested information, or NULL if index is invalid

// Get the D-Bus service name of a tray item
const char* tray_apps_get_item_name(int index);

// Get the title of a tray item
const char* tray_apps_get_item_title(int index);

// Get the tooltip text of a tray item
const char* tray_apps_get_item_tooltip(int index);

// Get the status of a tray item (e.g., "Active", "Passive", "NeedsAttention")
const char* tray_apps_get_item_status(int index);

// Check if a tray item is a menu item
// Returns: TRUE if the item is a menu, FALSE otherwise
gboolean tray_apps_item_is_menu(int index);

#endif // TRAY_APPS_H