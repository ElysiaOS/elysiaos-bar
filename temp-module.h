#ifndef TEMP_MODULE_H
#define TEMP_MODULE_H

#include <gtk/gtk.h>
#include <glib.h>
#include <time.h>

// Temperature module structure
typedef struct {
    GtkWidget *temp_container;
    GtkWidget *temp_icon;
    GtkWidget *temp_label;
    int temperature;
    char temp_text[32];
    guint temp_update_timer;
    guint tooltip_update_timer; // Timer for tooltip updates
    gboolean tooltip_active;     // Flag to indicate if tooltip is active
    char cached_tooltip[512];    // Cached tooltip data
    time_t last_tooltip_update;  // Last time tooltip was updated
} TemperatureModule;

// Temperature module function declarations
TemperatureModule* create_temp_module();
void cleanup_temp_module(TemperatureModule* temp);
void update_temp_display(TemperatureModule* temp);
gboolean temp_update_timer(gpointer data);
const char* get_temp_icon_path(int temperature);
int get_current_temperature();
void get_temp_text(char* temp_text);
void get_temp_tooltip_info(TemperatureModule* temp, char* tooltip_text, size_t buffer_size);
void on_temp_clicked(GtkWidget *widget, gpointer data);
gboolean on_temp_button_press(GtkWidget *widget, GdkEventButton *event, gpointer data);
gboolean on_temp_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean on_temp_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean temp_tooltip_update_timer(gpointer data);
void apply_temp_module_css(GtkCssProvider *provider);

// Helper function to get the container widget
GtkWidget* temp_module_get_container(TemperatureModule* temp);

#endif // TEMP_MODULE_H
