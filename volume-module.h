#ifndef VOLUME_MODULE_H
#define VOLUME_MODULE_H

#include <gtk/gtk.h>
#include <glib.h>
#include <time.h>

// Volume module structure
typedef struct {
    GtkWidget *volume_container;
    GtkWidget *volume_icon;
    GtkWidget *volume_label;
    int volume_percentage;
    char volume_text[32];
    guint volume_update_timer;
    guint tooltip_update_timer; // Timer for tooltip updates
    gboolean tooltip_active;     // Flag to indicate if tooltip is active
    char cached_tooltip[512];    // Cached tooltip data
    time_t last_tooltip_update;  // Last time tooltip was updated
} VolumeModule;

// Volume module function declarations
VolumeModule* create_volume_module();
void cleanup_volume_module(VolumeModule* volume);
void update_volume_display(VolumeModule* volume);
gboolean volume_update_timer(gpointer data);
const char* get_volume_icon_path();
int get_current_volume();
void get_volume_text(char* volume_text);
void get_volume_tooltip_info(VolumeModule* volume, char* tooltip_text, size_t buffer_size);
void on_volume_clicked(GtkWidget *widget, gpointer data);
gboolean on_volume_scroll_event(GtkWidget *widget, GdkEventScroll *event, gpointer data);
gboolean on_volume_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean on_volume_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean volume_tooltip_update_timer(gpointer data);
void apply_volume_module_css(GtkCssProvider *provider);

// Helper function to get the container widget
GtkWidget* volume_module_get_container(VolumeModule* volume);

#endif // VOLUME_MODULE_H
