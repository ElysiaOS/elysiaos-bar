// System Tray Apps Implementation for Battery Bar
// Simple client-side implementation that connects to existing SNI services
// Compile with: gcc -c tray-apps.c `pkg-config --cflags --libs gtk+-3.0 gio-2.0 dbusmenu-gtk3-0.4`

#include "tray-apps.h"
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <libdbusmenu-gtk/dbusmenu-gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

// D-Bus interfaces
#define SNI_WATCHER_SERVICE "org.kde.StatusNotifierWatcher"
#define SNI_WATCHER_PATH "/StatusNotifierWatcher"
#define SNI_WATCHER_INTERFACE "org.kde.StatusNotifierWatcher"
#define SNI_ITEM_INTERFACE "org.kde.StatusNotifierItem"

// Tray item structure
typedef struct {
    char* name;                      // D-Bus service name
    char* object_path;               // Object path
    GdkPixbuf* pixbuf;              // Icon pixbuf
    int width, height;               // Icon dimensions
    char* tooltip;                   // Tooltip text
    char* menu_object_path;          // Menu object path
    char* title;                     // Item title
    char* status;                    // Item status
    
    GtkWidget* button;               // GTK button widget
    GtkWidget* icon_image;           // Icon image widget
    DbusmenuGtkMenu* dbus_menu;      // D-Bus menu
    GDBusProxy* proxy;               // D-Bus proxy for the item
    
    guint name_watcher_id;           // Name watcher ID
    guint property_watcher_id;       // Property change watcher ID
    guint new_icon_signal_id;        // NewIcon signal subscription ID
    guint new_tooltip_signal_id;     // NewToolTip signal subscription ID
    guint new_title_signal_id;       // NewTitle signal subscription ID
    guint new_status_signal_id;      // NewStatus signal subscription ID
    gboolean gathering_properties;   // Currently gathering properties
    gboolean visible;                // Item is visible
    gboolean is_menu;                // Item is a menu
    time_t last_seen;                // Timestamp of when this item was last seen
	volatile gboolean destroying;    // Being torn down; ignore further callbacks
} TrayItem;

// Tray manager structure
typedef struct {
    GDBusConnection* connection;
    GList* items;                    // List of TrayItem*
    GtkWidget* container;            // Container widget
    guint host_id;                   // Host registration ID
    guint watcher_id;                // Watcher service ID
    gboolean initialized;
    gboolean has_sni;                // SNI support available
} TrayManager;

static TrayManager tray_manager = {0};

// Forward declarations
static void tray_item_free(TrayItem* item);
static void gather_item_properties(TrayItem* item);
static void update_tray_item_icon(TrayItem* item);
static void update_tray_item_tooltip(TrayItem* item);
static void add_tray_item(TrayItem* item);
static void remove_tray_item(TrayItem* item);
static void on_name_vanished(GDBusConnection* connection, const char* name, gpointer user_data);
static void on_property_changed(GDBusConnection* connection, const char* sender_name, 
                               const char* object_path, const char* interface_name,
                               const char* signal_name, GVariant* parameters, gpointer user_data);
static gboolean periodic_sni_check(gpointer user_data);
static char* extract_dbus_name(const char* full_name);
static char* extract_item_name_from_service(const char* service);
static gboolean is_dbus_service_alive(const char* service_name);
static gboolean validate_tray_item(TrayItem* item);

// Utility function to convert ARGB32 pixbuf data to proper format
static GdkPixbuf* convert_argb32_to_pixbuf(guint8* data, int width, int height) {
    // Convert ARGB32 network order to RGBA
    for (int i = 0; i < width * height; i++) {
        guint8* pixel = &data[i * 4];
        guint8 a = pixel[0], r = pixel[1], g = pixel[2], b = pixel[3];
        // Swap to RGBA
        pixel[0] = r;
        pixel[1] = g; 
        pixel[2] = b;
        pixel[3] = a;
    }
    
    // Create pixbuf from data
    GdkPixbuf* original_pixbuf = gdk_pixbuf_new_from_data(data, GDK_COLORSPACE_RGB, TRUE, 8, 
                                   width, height, width * 4,
                                   (GdkPixbufDestroyNotify)g_free, NULL);
    
    // Scale to consistent 20x20 size
    GdkPixbuf* scaled_pixbuf = gdk_pixbuf_scale_simple(original_pixbuf, 20, 20, GDK_INTERP_BILINEAR);
    g_object_unref(original_pixbuf);
    
    return scaled_pixbuf;
}

// Create a new tray item
static TrayItem* tray_item_new(const char* name, const char* object_path) {
    TrayItem* item = g_new0(TrayItem, 1);
    item->name = g_strdup(name);
    item->object_path = g_strdup(object_path);
    item->tooltip = g_strdup("");
    item->menu_object_path = g_strdup("");
    item->title = g_strdup("");
    item->status = g_strdup("");
    item->visible = FALSE;
    item->gathering_properties = FALSE;
    item->is_menu = FALSE;
    item->last_seen = time(NULL);
	item->destroying = FALSE;
    
    return item;
}

// Free a tray item
static void tray_item_free(TrayItem* item) {
    if (!item) return;
	
	// If already destroying, proceed to final free
    
    // CRITICAL: Unsubscribe from all signals BEFORE destroying widgets
    // This prevents callbacks from firing with invalid pointers
    if (item->name_watcher_id > 0 && tray_manager.connection) {
        g_bus_unwatch_name(item->name_watcher_id);
        item->name_watcher_id = 0;
    }
    if (item->property_watcher_id > 0 && tray_manager.connection) {
        g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->property_watcher_id);
        item->property_watcher_id = 0;
    }
    if (item->new_icon_signal_id > 0 && tray_manager.connection) {
        g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_icon_signal_id);
        item->new_icon_signal_id = 0;
    }
    if (item->new_tooltip_signal_id > 0 && tray_manager.connection) {
        g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_tooltip_signal_id);
        item->new_tooltip_signal_id = 0;
    }
    if (item->new_title_signal_id > 0 && tray_manager.connection) {
        g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_title_signal_id);
        item->new_title_signal_id = 0;
    }
    if (item->new_status_signal_id > 0 && tray_manager.connection) {
        g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_status_signal_id);
        item->new_status_signal_id = 0;
    }
    if (item->proxy) {
        g_object_unref(item->proxy);
        item->proxy = NULL;
    }
    
    // CRITICAL: dbus_menu must be cleaned up BEFORE freeing strings/proxy
    // This prevents dbusmenu callbacks from accessing freed memory
    if (item->dbus_menu) {
        // Detach from parent if still attached
        if (item->button && GTK_IS_WIDGET(item->button) && GTK_IS_WIDGET(item->dbus_menu)) {
            gtk_menu_detach(GTK_MENU(item->dbus_menu));
        }
        // Destroy the menu widget if it's still valid
        if (GTK_IS_WIDGET(item->dbus_menu)) {
            gtk_widget_destroy(GTK_WIDGET(item->dbus_menu));
        }
        item->dbus_menu = NULL;
    }
    
    g_free(item->name);
    g_free(item->object_path);
    g_free(item->tooltip);
    g_free(item->menu_object_path);
    g_free(item->title);
    g_free(item->status);
    
    if (item->pixbuf) {
        g_object_unref(item->pixbuf);
        item->pixbuf = NULL;
    }
    
    g_free(item);
}

// Handle button click events
static gboolean on_tray_button_clicked(GtkWidget* widget, GdkEventButton* event, gpointer user_data) {
    TrayItem* item = (TrayItem*)user_data;
    
    // Safety check: ensure item is still valid and visible
    if (!item || !item->visible || !item->name) {
        return FALSE;
    }
    
    if (event->button == 1) {
        // Left click - activate
        if (tray_manager.connection && item->object_path) {
            // Use async call to avoid blocking if service is dead
            g_dbus_connection_call(tray_manager.connection,
                                 item->name,
                                 item->object_path,
                                 SNI_ITEM_INTERFACE,
                                 "Activate",
                                 g_variant_new("(ii)", (int)event->x, (int)event->y),
                                 NULL,
                                 G_DBUS_CALL_FLAGS_NONE,
                                 2000, // 2 second timeout
                                 NULL,
                                 NULL,
                                 NULL);
        }
        return TRUE;
    } else if (event->button == 3) {
        // Right click - show context menu
        // CRITICAL: Check if dbus_menu is still valid before using it
        if (item->dbus_menu && GTK_IS_WIDGET(item->dbus_menu) && item->visible) {
            gtk_menu_popup_at_pointer(GTK_MENU(item->dbus_menu), (GdkEvent*)event);
        } else if (tray_manager.connection && item->object_path) {
            // Fallback - call ContextMenu method
            g_dbus_connection_call(tray_manager.connection,
                                 item->name,
                                 item->object_path,
                                 SNI_ITEM_INTERFACE,
                                 "ContextMenu",
                                 g_variant_new("(ii)", (int)event->x, (int)event->y),
                                 NULL,
                                 G_DBUS_CALL_FLAGS_NONE,
                                 2000, // 2 second timeout
                                 NULL,
                                 NULL,
                                 NULL);
        }
        return TRUE;
    }
    
    return FALSE;
}

// Handle scroll events
static gboolean on_tray_scroll_event(GtkWidget* widget, GdkEventScroll* event, gpointer user_data) {
    TrayItem* item = (TrayItem*)user_data;
    
    if (!tray_manager.connection || !item->name || !item->object_path) {
        return FALSE;
    }
    
    int delta = 0;
    const char* orientation = "vertical";
    
    if (event->direction == GDK_SCROLL_UP) {
        delta = 120;
    } else if (event->direction == GDK_SCROLL_DOWN) {
        delta = -120;
    } else if (event->direction == GDK_SCROLL_LEFT) {
        delta = -120;
        orientation = "horizontal";
    } else if (event->direction == GDK_SCROLL_RIGHT) {
        delta = 120;
        orientation = "horizontal";
    } else if (event->direction == GDK_SCROLL_SMOOTH) {
        if (event->delta_y < 0) {
            delta = 120;
        } else if (event->delta_y > 0) {
            delta = -120;
        } else if (event->delta_x < 0) {
            delta = -120;
            orientation = "horizontal";
        } else if (event->delta_x > 0) {
            delta = 120;
            orientation = "horizontal";
        }
    }
    
    if (delta != 0) {
        g_dbus_connection_call(tray_manager.connection,
                             item->name,
                             item->object_path,
                             SNI_ITEM_INTERFACE,
                             "Scroll",
                             g_variant_new("(is)", delta, orientation),
                             NULL,
                             G_DBUS_CALL_FLAGS_NONE,
                             -1,
                             NULL,
                             NULL,
                             NULL);
        return TRUE;
    }
    
    return FALSE;
}

// Update tray item icon - called when NewIcon signal is received
static void update_tray_item_icon(TrayItem* item) {
    if (!item || item->destroying || !item->visible || !item->name || !tray_manager.connection) {
        return;
    }
    
    // g_print("Updating icon for %s\n", item->name);
    
    char* dbus_name = extract_dbus_name(item->name);
    if (!dbus_name) return;
    
    GError* error = NULL;
    GVariant* result = g_dbus_connection_call_sync(
        tray_manager.connection,
        dbus_name,
        item->object_path,
        "org.freedesktop.DBus.Properties",
        "GetAll",
        g_variant_new("(s)", SNI_ITEM_INTERFACE),
        G_VARIANT_TYPE("(a{sv})"),
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        NULL,
        &error);
    
    g_free(dbus_name);
    
    if (error) {
        g_warning("Failed to get properties for icon update on %s: %s", item->name, error->message);
        g_error_free(error);
        return;
    }
    
    GVariant* properties = g_variant_get_child_value(result, 0);
    gboolean got_icon = FALSE;
    GdkPixbuf* new_pixbuf = NULL;
    
    // Try IconName first
    GVariant* icon_name_variant = g_variant_lookup_value(properties, "IconName", NULL);
    if (icon_name_variant) {
        const char* icon_name = g_variant_get_string(icon_name_variant, NULL);
        if (icon_name && strlen(icon_name) > 0) {
            GtkIconTheme* theme = gtk_icon_theme_get_default();
            GError* icon_error = NULL;
            
            // Check for IconThemePath and add it to search path
            GVariant* icon_theme_path_variant = g_variant_lookup_value(properties, "IconThemePath", NULL);
            if (icon_theme_path_variant) {
                const char* theme_path = g_variant_get_string(icon_theme_path_variant, NULL);
                if (theme_path && strlen(theme_path) > 0) {
                    gtk_icon_theme_append_search_path(theme, theme_path);
                    g_print("Added icon theme path for update: %s\n", theme_path);
                }
                g_variant_unref(icon_theme_path_variant);
            }
            
            if (g_path_is_absolute(icon_name)) {
                new_pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_name, 20, 20, TRUE, &icon_error);
            } else {
                new_pixbuf = gtk_icon_theme_load_icon(theme, icon_name, 20, GTK_ICON_LOOKUP_FORCE_SIZE, &icon_error);
            }
            
            if (new_pixbuf) {
                got_icon = TRUE;
                // g_print("Successfully updated icon: %s\n", icon_name);
            } else if (icon_error) {
                g_warning("Failed to load icon %s: %s", icon_name, icon_error->message);
                g_error_free(icon_error);
            }
        }
        g_variant_unref(icon_name_variant);
    }
    
    // Fallback to IconPixmap
    if (!got_icon) {
        GVariant* icon_pixmap_variant = g_variant_lookup_value(properties, "IconPixmap", NULL);
        if (icon_pixmap_variant) {
            GVariantIter* iter = NULL;
            g_variant_get(icon_pixmap_variant, "a(iiay)", &iter);
            
            if (g_variant_iter_n_children(iter) > 0) {
                int width, height;
                GVariantIter* data_iter = NULL;
                
                if (g_variant_iter_next(iter, "(iiay)", &width, &height, &data_iter)) {
                    guint8* icon_data = g_new(guint8, width * height * 4);
                    guint8 byte;
                    int i = 0;
                    
                    while (g_variant_iter_next(data_iter, "y", &byte) && i < width * height * 4) {
                        icon_data[i++] = byte;
                    }
                    
                    if (i == width * height * 4) {
                        new_pixbuf = convert_argb32_to_pixbuf(icon_data, width, height);
                        got_icon = TRUE;
                    } else {
                        g_free(icon_data);
                    }
                    
                    g_variant_iter_free(data_iter);
                }
            }
            
            g_variant_iter_free(iter);
            g_variant_unref(icon_pixmap_variant);
        }
    }
    
    // Update the icon in the UI
    if (got_icon && new_pixbuf) {
        if (item->pixbuf) {
            g_object_unref(item->pixbuf);
        }
        item->pixbuf = new_pixbuf;
        item->width = gdk_pixbuf_get_width(new_pixbuf);
        item->height = gdk_pixbuf_get_height(new_pixbuf);
        
        if (item->icon_image) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(item->icon_image), new_pixbuf);
        }
        
        g_print("Successfully updated icon for %s\n", item->name);
    }
    
    g_variant_unref(properties);
    g_variant_unref(result);
}

// Update tray item tooltip - called when NewToolTip signal is received
static void update_tray_item_tooltip(TrayItem* item) {
    if (!item || item->destroying || !item->visible || !item->name || !tray_manager.connection) {
        return;
    }
    
    // g_print("Updating tooltip for %s\n", item->name);
    
    char* dbus_name = extract_dbus_name(item->name);
    if (!dbus_name) return;
    
    GError* error = NULL;
    GVariant* result = g_dbus_connection_call_sync(
        tray_manager.connection,
        dbus_name,
        item->object_path,
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", SNI_ITEM_INTERFACE, "ToolTip"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        NULL,
        &error);
    
    g_free(dbus_name);
    
    if (error) {
        g_warning("Failed to get tooltip for %s: %s", item->name, error->message);
        g_error_free(error);
        return;
    }
    
    GVariant* variant_value = g_variant_get_child_value(result, 0);
    GVariant* tooltip_variant = g_variant_get_variant(variant_value);
    
    if (tooltip_variant) {
        if (g_variant_is_container(tooltip_variant) && g_variant_n_children(tooltip_variant) >= 4) {
            const char* title = NULL;
            g_variant_get_child(tooltip_variant, 2, "&s", &title);
            if (title) {
                g_free(item->tooltip);
                item->tooltip = g_strdup(title);
                if (item->button) {
                    gtk_widget_set_tooltip_text(item->button, item->tooltip);
                }
                // g_print("Successfully updated tooltip for %s: %s\n", item->name, item->tooltip);
            }
        }
        g_variant_unref(tooltip_variant);
    }
    
    g_variant_unref(variant_value);
    g_variant_unref(result);
}

// Callback for property gathering
static void on_properties_gathered(GObject* source, GAsyncResult* result, gpointer user_data) {
    TrayItem* item = (TrayItem*)user_data;
    GError* error = NULL;
    
    // Safety check: ensure item is still valid
    if (!item || item->destroying || !item->name) {
        return;
    }
    
    item->gathering_properties = FALSE;
    
    GVariant* properties_result = g_dbus_connection_call_finish(tray_manager.connection, result, &error);
    if (error) {
        g_warning("Failed to get properties for %s: %s", item->name, error->message);
        g_error_free(error);
        return;
    }
    
    GVariant* properties = g_variant_get_child_value(properties_result, 0);
    
    // Get title
    GVariant* title_variant = g_variant_lookup_value(properties, "Title", NULL);
    if (title_variant) {
        const char* title = g_variant_get_string(title_variant, NULL);
        if (title) {
            g_free(item->title);
            item->title = g_strdup(title);
        }
        g_variant_unref(title_variant);
    }
    
    // Get status
    GVariant* status_variant = g_variant_lookup_value(properties, "Status", NULL);
    if (status_variant) {
        const char* status = g_variant_get_string(status_variant, NULL);
        if (status) {
            g_free(item->status);
            item->status = g_strdup(status);
        }
        g_variant_unref(status_variant);
    }
    
    // Get tooltip
    GVariant* tooltip_variant = g_variant_lookup_value(properties, "ToolTip", NULL);
    if (tooltip_variant) {
        if (g_variant_is_container(tooltip_variant) && g_variant_n_children(tooltip_variant) >= 4) {
            const char* title = NULL;
            g_variant_get_child(tooltip_variant, 2, "&s", &title);
            if (title) {
                g_free(item->tooltip);
                item->tooltip = g_strdup(title);
            }
        } else {
            const char* title = g_variant_get_string(tooltip_variant, NULL);
            if (title) {
                g_free(item->tooltip);
                item->tooltip = g_strdup(title);
            }
        }
        g_variant_unref(tooltip_variant);
    }
    
    // Fallback to Title if no tooltip
    if (strlen(item->tooltip) == 0 && strlen(item->title) > 0) {
        g_free(item->tooltip);
        item->tooltip = g_strdup(item->title);
    }
    
    // Get menu object path
    GVariant* menu_variant = g_variant_lookup_value(properties, "Menu", NULL);
    if (menu_variant) {
        const char* menu_path = NULL;
        g_variant_get(menu_variant, "&o", &menu_path);
        if (menu_path && strlen(menu_path) > 1) {
            g_free(item->menu_object_path);
            item->menu_object_path = g_strdup(menu_path);
        }
        g_variant_unref(menu_variant);
    }
    
    // Check if item is a menu
    GVariant* is_menu_variant = g_variant_lookup_value(properties, "ItemIsMenu", NULL);
    if (is_menu_variant) {
        item->is_menu = g_variant_get_boolean(is_menu_variant);
        g_variant_unref(is_menu_variant);
    }
    
    // Try to get icon from IconName first
    gboolean got_icon = FALSE;
    GVariant* icon_name_variant = g_variant_lookup_value(properties, "IconName", NULL);
    if (icon_name_variant) {
        const char* icon_name = g_variant_get_string(icon_name_variant, NULL);
        if (icon_name && strlen(icon_name) > 0) {
            GtkIconTheme* theme = gtk_icon_theme_get_default();
            GError* icon_error = NULL;
            
            // Check for IconThemePath and add it to search path
            GVariant* icon_theme_path_variant = g_variant_lookup_value(properties, "IconThemePath", NULL);
            if (icon_theme_path_variant) {
                const char* theme_path = g_variant_get_string(icon_theme_path_variant, NULL);
                if (theme_path && strlen(theme_path) > 0) {
                    gtk_icon_theme_append_search_path(theme, theme_path);
                    g_print("Added icon theme path: %s\n", theme_path);
                }
                g_variant_unref(icon_theme_path_variant);
            }
            
            if (g_path_is_absolute(icon_name)) {
                item->pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_name, 20, 20, TRUE, &icon_error);
            } else {
                item->pixbuf = gtk_icon_theme_load_icon(theme, icon_name, 20, GTK_ICON_LOOKUP_FORCE_SIZE, &icon_error);
            }
            
            if (item->pixbuf) {
                item->width = gdk_pixbuf_get_width(item->pixbuf);
                item->height = gdk_pixbuf_get_height(item->pixbuf);
                got_icon = TRUE;
                g_print("Successfully loaded icon: %s\n", icon_name);
            } else if (icon_error) {
                g_warning("Failed to load icon %s: %s", icon_name, icon_error->message);
                g_error_free(icon_error);
            }
        }
        g_variant_unref(icon_name_variant);
    }
    
    // Fallback to IconPixmap if IconName failed
    if (!got_icon) {
        GVariant* icon_pixmap_variant = g_variant_lookup_value(properties, "IconPixmap", NULL);
        if (icon_pixmap_variant) {
            GVariantIter* iter = NULL;
            g_variant_get(icon_pixmap_variant, "a(iiay)", &iter);
            
            if (g_variant_iter_n_children(iter) > 0) {
                int width, height;
                GVariantIter* data_iter = NULL;
                
                if (g_variant_iter_next(iter, "(iiay)", &width, &height, &data_iter)) {
                    guint8* icon_data = g_new(guint8, width * height * 4);
                    guint8 byte;
                    int i = 0;
                    
                    while (g_variant_iter_next(data_iter, "y", &byte) && i < width * height * 4) {
                        icon_data[i++] = byte;
                    }
                    
                    if (i == width * height * 4) {
                        item->pixbuf = convert_argb32_to_pixbuf(icon_data, width, height);
                        item->width = 20;
                        item->height = 20;
                        got_icon = TRUE;
                    } else {
                        g_free(icon_data);
                    }
                    
                    g_variant_iter_free(data_iter);
                }
            }
            
            g_variant_iter_free(iter);
            g_variant_unref(icon_pixmap_variant);
        }
    }
    
    if (got_icon && item->pixbuf) {
        add_tray_item(item);
    } else {
        g_warning("Could not load icon for tray item %s", item->name);
    }
    
    g_variant_unref(properties);
    g_variant_unref(properties_result);
}

// Gather properties for a tray item
static void gather_item_properties(TrayItem* item) {
    if (item->gathering_properties || !tray_manager.connection) {
        return;
    }
    
    item->gathering_properties = TRUE;
    
    g_print("Gathering properties for %s at %s\n", item->name, item->object_path);
    
    char* dbus_name = extract_dbus_name(item->name);
    g_print("Using D-Bus name: %s\n", dbus_name);
    
    GError* error = NULL;
    item->proxy = g_dbus_proxy_new_sync(
        tray_manager.connection,
        G_DBUS_PROXY_FLAGS_NONE,
        NULL,
        dbus_name,
        item->object_path,
        SNI_ITEM_INTERFACE,
        NULL,
        &error);
    
    g_free(dbus_name);
    
    if (error) {
        g_warning("Failed to create proxy for %s at %s: %s", item->name, item->object_path, error->message);
        g_error_free(error);
        item->gathering_properties = FALSE;
        return;
    }
    
    g_print("Successfully created proxy for %s\n", item->name);
    
    char* signal_dbus_name = extract_dbus_name(item->name);
    
    // Subscribe to NewIcon signal for automatic icon updates
    item->new_icon_signal_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        signal_dbus_name,
        SNI_ITEM_INTERFACE,
        "NewIcon",
        item->object_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_property_changed,
        item,
        NULL);
    
    // Subscribe to NewToolTip signal
    item->new_tooltip_signal_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        signal_dbus_name,
        SNI_ITEM_INTERFACE,
        "NewToolTip",
        item->object_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_property_changed,
        item,
        NULL);
    
    // Subscribe to NewTitle signal
    item->new_title_signal_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        signal_dbus_name,
        SNI_ITEM_INTERFACE,
        "NewTitle",
        item->object_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_property_changed,
        item,
        NULL);
    
    // Subscribe to NewStatus signal
    item->new_status_signal_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        signal_dbus_name,
        SNI_ITEM_INTERFACE,
        "NewStatus",
        item->object_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_property_changed,
        item,
        NULL);
    
    g_free(signal_dbus_name);
    
    char* call_dbus_name = extract_dbus_name(item->name);
    
    g_dbus_connection_call(
        tray_manager.connection,
        call_dbus_name,
        item->object_path,
        "org.freedesktop.DBus.Properties",
        "GetAll",
        g_variant_new("(s)", SNI_ITEM_INTERFACE),
        G_VARIANT_TYPE("(a{sv})"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        on_properties_gathered,
        item);
    
    g_free(call_dbus_name);
}

// Add a tray item to the UI
static void add_tray_item(TrayItem* item) {
    if (!item->pixbuf || item->visible) {
        return;
    }
    
    item->button = gtk_button_new();
    gtk_widget_set_name(item->button, "tray-icon-button");
    gtk_widget_set_size_request(item->button, 28, 28);
    gtk_widget_set_can_focus(item->button, FALSE);
    gtk_widget_set_tooltip_text(item->button, item->tooltip);
    
    item->icon_image = gtk_image_new_from_pixbuf(item->pixbuf);
    gtk_widget_set_size_request(item->icon_image, 20, 20);
    gtk_container_add(GTK_CONTAINER(item->button), item->icon_image);
    
    g_signal_connect(item->button, "button-press-event", G_CALLBACK(on_tray_button_clicked), item);
    g_signal_connect(item->button, "scroll-event", G_CALLBACK(on_tray_scroll_event), item);
    gtk_widget_add_events(item->button, GDK_SCROLL_MASK);
    
    if (strlen(item->menu_object_path) > 1) {
        item->dbus_menu = (DbusmenuGtkMenu*)dbusmenu_gtkmenu_new(item->name, item->menu_object_path);
        if (item->dbus_menu) {
            gtk_menu_attach_to_widget(GTK_MENU(item->dbus_menu), item->button, NULL);
        }
    }
    
    char* watch_name = extract_dbus_name(item->name);
    if (watch_name) {
        item->name_watcher_id = g_bus_watch_name_on_connection(
            tray_manager.connection,
            watch_name,
            G_BUS_NAME_WATCHER_FLAGS_NONE,
            NULL,
            on_name_vanished,
            item,
            NULL);
        g_print("Watching D-Bus name: %s for item: %s\n", watch_name, item->name);
        g_free(watch_name);
    } else {
        g_warning("Failed to extract D-Bus name for watching: %s", item->name);
    }
    
    item->property_watcher_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        item->name,
        SNI_ITEM_INTERFACE,
        NULL,
        item->object_path,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_property_changed,
        item,
        NULL);
    
    gtk_box_pack_start(GTK_BOX(tray_manager.container), item->button, FALSE, FALSE, 2);
    gtk_widget_show_all(item->button);
    item->visible = TRUE;
    
    g_print("Added tray item: %s (title: %s, status: %s)\n", item->name, item->title, item->status);
}

static void remove_tray_item(TrayItem* item) {
	if (!item || !item->visible) {
        return;
    }
    
    // CRITICAL: Clean up dbus_menu FIRST before any widget destruction
    // This prevents dbusmenu from trying to access dead D-Bus connections
    if (item->dbus_menu) {
        // Disconnect from parent widget first to prevent callbacks
        if (item->button && GTK_IS_WIDGET(item->button)) {
            gtk_menu_detach(GTK_MENU(item->dbus_menu));
        }
        
        // Destroy the menu widget if it's still valid
        if (GTK_IS_WIDGET(item->dbus_menu)) {
            gtk_widget_destroy(GTK_WIDGET(item->dbus_menu));
        }
        item->dbus_menu = NULL;
    }
    
    // Check if widget is still valid before removing
    if (item->button && GTK_IS_WIDGET(item->button) && tray_manager.container) {
        // Disconnect all signals first to prevent callbacks during destruction
        g_signal_handlers_disconnect_matched(item->button, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, item);
        
        // Remove from container (this will unref the widget)
        gtk_container_remove(GTK_CONTAINER(tray_manager.container), item->button);
        
        // Don't set to NULL immediately, let the container handle it
        item->button = NULL;
        item->icon_image = NULL;
    }
    
    item->visible = FALSE;
    g_print("Removed tray item: %s\n", item->name ? item->name : "(null)");
}

// Defer final free to idle to avoid race with queued D-Bus callbacks
static gboolean finalize_tray_item_free_idle(gpointer data) {
	TrayItem* item = (TrayItem*)data;
	tray_item_free(item);
	return FALSE;
}

static void schedule_tray_item_free(TrayItem* item) {
	if (!item) return;
	if (item->destroying) return;
	item->destroying = TRUE;

	// Ensure UI is removed and menu destroyed now
	remove_tray_item(item);

	// Proactively unsubscribe signals/watchers to stop further callbacks
	if (item->name_watcher_id > 0 && tray_manager.connection) {
		g_bus_unwatch_name(item->name_watcher_id);
		item->name_watcher_id = 0;
	}
	if (item->property_watcher_id > 0 && tray_manager.connection) {
		g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->property_watcher_id);
		item->property_watcher_id = 0;
	}
	if (item->new_icon_signal_id > 0 && tray_manager.connection) {
		g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_icon_signal_id);
		item->new_icon_signal_id = 0;
	}
	if (item->new_tooltip_signal_id > 0 && tray_manager.connection) {
		g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_tooltip_signal_id);
		item->new_tooltip_signal_id = 0;
	}
	if (item->new_title_signal_id > 0 && tray_manager.connection) {
		g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_title_signal_id);
		item->new_title_signal_id = 0;
	}
	if (item->new_status_signal_id > 0 && tray_manager.connection) {
		g_dbus_connection_signal_unsubscribe(tray_manager.connection, item->new_status_signal_id);
		item->new_status_signal_id = 0;
	}

	// Delay the actual free to after current main-loop iteration
	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, finalize_tray_item_free_idle, item, NULL);
}

static TrayItem* find_item_by_name(const char* name) {
    for (GList* l = tray_manager.items; l; l = l->next) {
        TrayItem* item = (TrayItem*)l->data;
        if (g_strcmp0(item->name, name) == 0) {
            return item;
        }
    }
    return NULL;
}

// Run removal on GTK main loop by name to avoid cross-thread destruction
typedef struct {
    char* name;
    gboolean is_service; // whether the input is service or unique name
} RemoveByNameRequest;

static gboolean remove_item_by_name_idle(gpointer data) {
    RemoveByNameRequest* req = (RemoveByNameRequest*)data;
    if (!req || !req->name) {
        g_free(req);
        return FALSE;
    }
    TrayItem* item = find_item_by_name(req->name);
    if (item) {
        tray_manager.items = g_list_remove(tray_manager.items, item);
        schedule_tray_item_free(item);
    }
    g_free(req->name);
    g_free(req);
    return FALSE;
}

static void queue_remove_item_by_name(const char* name) {
    if (!name) return;
    RemoveByNameRequest* req = g_new0(RemoveByNameRequest, 1);
    req->name = g_strdup(name);
    req->is_service = TRUE;
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, remove_item_by_name_idle, req, NULL);
}

static void on_name_vanished(GDBusConnection* connection, const char* name, gpointer user_data) {
    // IMPORTANT: Do not trust user_data here; it may point to freed memory if another
    // path (e.g., Unregistered signal) already removed the item. Always re-resolve.
    g_print("Tray service vanished: %s\n", name);
    // Queue removal on main loop to avoid re-entrancy and thread issues
    queue_remove_item_by_name(name);
}

static void on_property_changed(GDBusConnection* connection, const char* sender_name,
                               const char* object_path, const char* interface_name,
                               const char* signal_name, GVariant* parameters, gpointer user_data) {
    TrayItem* item = (TrayItem*)user_data;
    
    // Safety check: ensure item is still valid and visible
    if (!item || item->destroying || !item->visible || !item->name) {
        return;
    }
    
    g_print("Property changed for %s: %s\n", item->name, signal_name);
    
    if (g_strcmp0(signal_name, "NewIcon") == 0) {
        // Icon changed - update it immediately
        update_tray_item_icon(item);
    } else if (g_strcmp0(signal_name, "NewToolTip") == 0) {
        // Tooltip changed - update it immediately
        update_tray_item_tooltip(item);
    } else if (g_strcmp0(signal_name, "NewTitle") == 0 || g_strcmp0(signal_name, "NewStatus") == 0) {
        // Re-gather properties for title/status updates
        gather_item_properties(item);
    }
}

static void on_status_notifier_item_registered(GDBusConnection* connection, const char* sender_name,
                                              const char* object_path, const char* interface_name,
                                              const char* signal_name, GVariant* parameters,
                                              gpointer user_data) {
    const char* service = NULL;
    g_variant_get(parameters, "(&s)", &service);
    
    if (!service) {
        g_warning("Received StatusNotifierItemRegistered signal with NULL service");
        return;
    }
    
    g_print("*** SIGNAL: New StatusNotifierItem registered: %s ***\n", service);
    
    char* name = NULL;
    char* object = NULL;
    
    if (g_str_has_prefix(service, "/")) {
        object = g_strdup(service);
        name = g_strdup(sender_name);
    } else {
        name = g_strdup(service);
        object = g_strdup("/StatusNotifierItem");
    }
    
    TrayItem* existing = find_item_by_name(name);
    if (existing) {
        g_print("Item %s already exists, skipping\n", name);
        g_free(name);
        g_free(object);
        return;
    }
    
    TrayItem* item = tray_item_new(name, object);
    tray_manager.items = g_list_prepend(tray_manager.items, item);
    
    gather_item_properties(item);
    
    g_free(name);
    g_free(object);
}

static void on_status_notifier_item_unregistered(GDBusConnection* connection, const char* sender_name,
                                                const char* object_path, const char* interface_name,
                                                const char* signal_name, GVariant* parameters,
                                                gpointer user_data) {
    const char* service = NULL;
    g_variant_get(parameters, "(&s)", &service);
    
    if (!service) {
        g_warning("Received StatusNotifierItemUnregistered signal with NULL service");
        return;
    }
    
    g_print("*** SIGNAL: StatusNotifierItem unregistered: %s ***\n", service);
    
    // Queue removal on main loop to avoid re-entrancy and thread issues
    queue_remove_item_by_name(service);
}

static void query_existing_sni_items(void) {
    if (!tray_manager.connection) {
        return;
    }
    
    GError* error = NULL;
    GVariant* result = g_dbus_connection_call_sync(
        tray_manager.connection,
        SNI_WATCHER_SERVICE,
        SNI_WATCHER_PATH,
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", SNI_WATCHER_INTERFACE, "RegisteredStatusNotifierItems"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error);
    
    if (error) {
        g_warning("Failed to query existing SNI items: %s", error->message);
        g_error_free(error);
        return;
    }
    
    g_print("SNI watcher response type: %s\n", g_variant_get_type_string(result));
    
    GVariant* items_array = NULL;
    
    if (g_variant_n_children(result) > 0) {
        GVariant* child = g_variant_get_child_value(result, 0);
        g_print("First child type: %s\n", g_variant_get_type_string(child));
        
        if (g_variant_is_of_type(child, G_VARIANT_TYPE_VARIANT)) {
            items_array = g_variant_get_variant(child);
            g_print("Unwrapped variant type: %s\n", g_variant_get_type_string(items_array));
        } else {
            items_array = child;
        }
        g_variant_unref(child);
    } else {
        g_warning("SNI watcher response has no children");
        g_variant_unref(result);
        return;
    }
    
    if (!items_array) {
        g_warning("Failed to get items array from SNI watcher response");
        g_variant_unref(result);
        return;
    }
    
    gsize n_items = 0;
    const gchar** items = g_variant_get_strv(items_array, &n_items);
    
    g_print("Found %zu existing SNI items\n", n_items);
    
    for (gsize i = 0; i < n_items; i++) {
        const char* service = items[i];
        g_print("Processing SNI item: %s\n", service);
        
        char* name = NULL;
        char* object = NULL;
        
        char* slash = strrchr(service, '/');
        if (slash) {
            // Handle all ayatana notification items (Steam, Remmina, Spotify, etc.)
            char* ayatana_slash = strstr(service, "/org/ayatana/NotificationItem");
            if (ayatana_slash && ayatana_slash > service) {
                name = g_strndup(service, ayatana_slash - service);
                object = g_strdup(ayatana_slash);
            } else {
                name = g_strndup(service, slash - service);
                object = g_strdup(slash);
            }
        } else {
            name = g_strdup(service);
            object = g_strdup("/StatusNotifierItem");
        }
        
        TrayItem* existing = find_item_by_name(name);
        if (existing) {
            g_print("Item %s already exists, skipping\n", name);
            g_free(name);
            g_free(object);
            continue;
        }
        
        TrayItem* item = tray_item_new(name, object);
        tray_manager.items = g_list_prepend(tray_manager.items, item);
        
        g_print("Created new tray item: %s at %s\n", name, object);
        gather_item_properties(item);
        
        g_free(name);
        g_free(object);
    }
    
    g_free(items);
    g_variant_unref(items_array);
    g_variant_unref(result);
}

static gboolean init_dbus_connection(void) {
    GError* error = NULL;
    
    tray_manager.connection = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    if (error) {
        g_warning("Failed to connect to D-Bus: %s", error->message);
        g_error_free(error);
        return FALSE;
    }
    
    query_existing_sni_items();
    
    guint reg_signal_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        NULL,
        SNI_WATCHER_INTERFACE,
        "StatusNotifierItemRegistered",
        SNI_WATCHER_PATH,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_status_notifier_item_registered,
        NULL,
        NULL);
    
    guint unreg_signal_id = g_dbus_connection_signal_subscribe(
        tray_manager.connection,
        NULL,
        SNI_WATCHER_INTERFACE,
        "StatusNotifierItemUnregistered",
        SNI_WATCHER_PATH,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_status_notifier_item_unregistered,
        NULL,
        NULL);
    
    if (reg_signal_id > 0 && unreg_signal_id > 0) {
        g_print("Successfully subscribed to SNI registration signals (reg: %u, unreg: %u)\n", reg_signal_id, unreg_signal_id);
    } else {
        g_warning("Failed to subscribe to SNI registration signals");
    }
    
    g_timeout_add_seconds(30, periodic_sni_check, NULL);
    
    return TRUE;
}

static gboolean periodic_sni_check(gpointer user_data) {
    if (!tray_manager.connection) {
        return TRUE;
    }
    
    GError* error = NULL;
    GVariant* result = g_dbus_connection_call_sync(
        tray_manager.connection,
        SNI_WATCHER_SERVICE,
        SNI_WATCHER_PATH,
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", SNI_WATCHER_INTERFACE, "RegisteredStatusNotifierItems"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        NULL,
        &error);
    
    if (error) {
        g_warning("Failed to query SNI items in periodic check: %s", error->message);
        g_error_free(error);
        return TRUE;
    }
    
    GVariant* items_array = NULL;
    if (g_variant_n_children(result) > 0) {
        GVariant* child = g_variant_get_child_value(result, 0);
        if (g_variant_is_of_type(child, G_VARIANT_TYPE_VARIANT)) {
            items_array = g_variant_get_variant(child);
        } else {
            items_array = child;
        }
        g_variant_unref(child);
    }
    
    if (!items_array) {
        g_variant_unref(result);
        return TRUE;
    }
    
    gsize n_items = 0;
    const gchar** items = g_variant_get_strv(items_array, &n_items);
    
    GHashTable* current_items = g_hash_table_new(g_str_hash, g_str_equal);
    for (gsize i = 0; i < n_items; i++) {
        g_hash_table_add(current_items, (gpointer)items[i]);
    }
    
    GList* to_remove = NULL;
    time_t now = time(NULL);
    
    GHashTable* registered_items = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (gsize i = 0; i < n_items; i++) {
        const char* service = items[i];
        char* service_name = extract_item_name_from_service(service);
        if (service_name) {
            g_hash_table_insert(registered_items, service_name, GINT_TO_POINTER(1));
        }
    }
    
    for (GList* l = tray_manager.items; l; l = l->next) {
        TrayItem* item = (TrayItem*)l->data;
        gboolean should_remove = FALSE;
        
        gboolean found_in_watcher = g_hash_table_contains(registered_items, item->name);
        
        if (!found_in_watcher) {
            should_remove = TRUE;
        } else {
            // Only validate every 5th check to reduce D-Bus load
            static int validation_counter = 0;
            if (++validation_counter % 5 == 0) {
                if (!validate_tray_item(item)) {
                    should_remove = TRUE;
                } else {
                    item->last_seen = now;
                }
            } else {
                item->last_seen = now;
            }
        }
        
        time_t age = now - item->last_seen;
        if (age > 60) { // Increased timeout to 60 seconds
            should_remove = TRUE;
        }
        
        if (should_remove) {
            to_remove = g_list_prepend(to_remove, item);
        }
    }
    
    g_hash_table_destroy(registered_items);
    
    for (GList* l = to_remove; l; l = l->next) {
        TrayItem* item = (TrayItem*)l->data;
        remove_tray_item(item);
        tray_manager.items = g_list_remove(tray_manager.items, item);
        tray_item_free(item);
    }
    g_list_free(to_remove);
    
    for (gsize i = 0; i < n_items; i++) {
        const char* service = items[i];
        
        char* name = NULL;
        char* object = NULL;
        char* slash = strrchr(service, '/');
        if (slash) {
            // Handle all ayatana notification items (Steam, Remmina, Spotify, etc.)
            char* ayatana_slash = strstr(service, "/org/ayatana/NotificationItem");
            if (ayatana_slash && ayatana_slash > service) {
                name = g_strndup(service, ayatana_slash - service);
                object = g_strdup(ayatana_slash);
            } else {
                name = g_strndup(service, slash - service);
                object = g_strdup(slash);
            }
        } else {
            name = g_strdup(service);
            object = g_strdup("/StatusNotifierItem");
        }
        
        TrayItem* existing = find_item_by_name(name);
        if (!existing) {
            TrayItem* item = tray_item_new(name, object);
            tray_manager.items = g_list_prepend(tray_manager.items, item);
            gather_item_properties(item);
        }
        
        g_free(name);
        g_free(object);
    }
    
    g_free(items);
    g_variant_unref(items_array);
    g_variant_unref(result);
    g_hash_table_destroy(current_items);
    
    return TRUE;
}

static char* extract_dbus_name(const char* full_name) {
    if (!full_name) return NULL;
    
    if (g_str_has_prefix(full_name, ":")) {
        // Handle all ayatana notification items (Steam, Remmina, Spotify, etc.)
        char* ayatana_slash = strstr(full_name, "/org/ayatana/NotificationItem");
        if (ayatana_slash && ayatana_slash > full_name) {
            return g_strndup(full_name, ayatana_slash - full_name);
        } else {
            return g_strdup(full_name);
        }
    } else {
        return g_strdup(full_name);
    }
}

static char* extract_item_name_from_service(const char* service) {
    if (!service) return NULL;
    
    char* slash = strrchr(service, '/');
    if (slash) {
        // Handle all ayatana notification items (Steam, Remmina, Spotify, etc.)
        char* ayatana_slash = strstr(service, "/org/ayatana/NotificationItem");
        if (ayatana_slash && ayatana_slash > service) {
            return g_strndup(service, ayatana_slash - service);
        } else {
            return g_strndup(service, slash - service);
        }
    } else {
        return g_strdup(service);
    }
}

static gboolean is_dbus_service_alive(const char* service_name) {
    if (!tray_manager.connection || !service_name) return FALSE;
    
    char* check_name = extract_dbus_name(service_name);
    if (!check_name) return FALSE;
    
    GError* error = NULL;
    GVariant* result = g_dbus_connection_call_sync(
        tray_manager.connection,
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "GetNameOwner",
        g_variant_new("(s)", check_name),
        G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NONE,
        3000,
        NULL,
        &error);
    
    g_free(check_name);
    
    if (error) {
        g_print("Service %s is not alive: %s\n", service_name, error->message);
        g_error_free(error);
        return FALSE;
    }
    
    if (result) {
        g_variant_unref(result);
        return TRUE;
    }
    
    return FALSE;
}

static gboolean validate_tray_item(TrayItem* item) {
    if (!item || !item->name) return FALSE;
    
    gboolean service_alive = is_dbus_service_alive(item->name);
    
    if (!service_alive) {
        return FALSE;
    }
    
    char* dbus_name = extract_dbus_name(item->name);
    if (!dbus_name) return FALSE;
    
    GError* error = NULL;
    GVariant* result = g_dbus_connection_call_sync(
        tray_manager.connection,
        dbus_name,
        item->object_path,
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", SNI_ITEM_INTERFACE, "Status"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        NULL,
        &error);
    
    g_free(dbus_name);
    
    if (error) {
        g_error_free(error);
        return FALSE;
    }
    
    if (result) {
        g_variant_unref(result);
        return TRUE;
    }
    
    return FALSE;
}

gboolean tray_apps_init(GtkWidget* container) {
    if (tray_manager.initialized) {
        g_warning("Tray apps already initialized");
        return FALSE;
    }
    
    if (!container || !GTK_IS_CONTAINER(container)) {
        g_warning("Invalid container for tray apps");
        return FALSE;
    }
    
    memset(&tray_manager, 0, sizeof(TrayManager));
    tray_manager.container = container;
    
    if (!init_dbus_connection()) {
        g_warning("Failed to initialize D-Bus connection for tray apps");
        return FALSE;
    }
    
    tray_manager.has_sni = TRUE;
    tray_manager.initialized = TRUE;
    g_print("Tray apps system initialized (client mode)\n");
    
    return TRUE;
}

void tray_apps_shutdown(void) {
    if (!tray_manager.initialized) {
        return;
    }
    
    g_print("Shutting down tray apps system\n");
    
    for (GList* l = tray_manager.items; l; l = l->next) {
        TrayItem* item = (TrayItem*)l->data;
        remove_tray_item(item);
        tray_item_free(item);
    }
    g_list_free(tray_manager.items);
    tray_manager.items = NULL;
    
    if (tray_manager.connection) {
        g_object_unref(tray_manager.connection);
    }
    
    memset(&tray_manager, 0, sizeof(TrayManager));
    g_print("Tray apps system shut down\n");
}

gboolean tray_apps_is_initialized(void) {
    return tray_manager.initialized;
}

gboolean tray_apps_has_sni_support(void) {
    return tray_manager.has_sni;
}

int tray_apps_get_count(void) {
    return g_list_length(tray_manager.items);
}

GtkWidget* tray_apps_get_container(void) {
    return tray_manager.container;
}

const char* tray_apps_get_item_name(int index) {
    if (index < 0 || index >= (int)g_list_length(tray_manager.items)) {
        return NULL;
    }
    
    GList* l = g_list_nth(tray_manager.items, index);
    TrayItem* item = (TrayItem*)l->data;
    return item->name;
}

const char* tray_apps_get_item_title(int index) {
    if (index < 0 || index >= (int)g_list_length(tray_manager.items)) {
        return NULL;
    }
    
    GList* l = g_list_nth(tray_manager.items, index);
    TrayItem* item = (TrayItem*)l->data;
    return item->title;
}

const char* tray_apps_get_item_tooltip(int index) {
    if (index < 0 || index >= (int)g_list_length(tray_manager.items)) {
        return NULL;
    }
    
    GList* l = g_list_nth(tray_manager.items, index);
    TrayItem* item = (TrayItem*)l->data;
    return item->tooltip;
}

const char* tray_apps_get_item_status(int index) {
    if (index < 0 || index >= (int)g_list_length(tray_manager.items)) {
        return NULL;
    }
    
    GList* l = g_list_nth(tray_manager.items, index);
    TrayItem* item = (TrayItem*)l->data;
    return item->status;
}

gboolean tray_apps_item_is_menu(int index) {
    if (index < 0 || index >= (int)g_list_length(tray_manager.items)) {
        return FALSE;
    }
    
    GList* l = g_list_nth(tray_manager.items, index);
    TrayItem* item = (TrayItem*)l->data;
    return item->is_menu;
}