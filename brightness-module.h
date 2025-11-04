#ifndef BRIGHTNESS_MODULE_H
#define BRIGHTNESS_MODULE_H

#include <gtk/gtk.h>
#include <glib.h>
#include <time.h>

// Brightness module structure
typedef struct {
    GtkWidget *brightness_container;
    GtkWidget *brightness_icon;
    GtkWidget *brightness_label;
    int brightness_percentage;
    char brightness_text[32];
    guint brightness_update_timer;
    guint tooltip_update_timer; // Timer for tooltip updates
    gboolean tooltip_active;     // Flag to indicate if tooltip is active
    char cached_tooltip[512];    // Cached tooltip data
    time_t last_tooltip_update;  // Last time tooltip was updated
} BrightnessModule;

// Brightness module function declarations
BrightnessModule* create_brightness_module();
void cleanup_brightness_module(BrightnessModule* brightness);
void update_brightness_display(BrightnessModule* brightness);
gboolean brightness_update_timer(gpointer data);
const char* get_brightness_icon_path();
int get_current_brightness();
void get_brightness_text(char* brightness_text);
void get_brightness_tooltip_info(BrightnessModule* brightness, char* tooltip_text, size_t buffer_size);
void on_brightness_clicked(GtkWidget *widget, gpointer data);
gboolean on_brightness_scroll_event(GtkWidget *widget, GdkEventScroll *event, gpointer data);
gboolean on_brightness_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean on_brightness_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean brightness_tooltip_update_timer(gpointer data);
void apply_brightness_module_css(GtkCssProvider *provider);

// Helper function to get the container widget
GtkWidget* brightness_module_get_container(BrightnessModule* brightness);

#endif // BRIGHTNESS_MODULE_H
