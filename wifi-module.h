#ifndef WIFI_MODULE_H
#define WIFI_MODULE_H

#include <gtk/gtk.h>
#include <glib.h>
#include <time.h>

// WiFi module structure
typedef struct {
    GtkWidget *wifi_container;
    GtkWidget *wifi_icon;
    GtkWidget *wifi_label;
    int signal_strength;
    char bandwidth_text[32];
    guint wifi_update_timer;
    guint tooltip_update_timer;
    gboolean tooltip_active;
} WiFiModule;

// WiFi module function declarations
WiFiModule* create_wifi_module();
void cleanup_wifi_module(WiFiModule *wifi);
void update_wifi_display(WiFiModule* wifi);
gboolean wifi_update_timer(gpointer data);
const char* get_wifi_icon_path(int signal_strength);
int get_wifi_signal_strength();
void get_wifi_bandwidth(char* bandwidth_text);
void get_wifi_tooltip_info(char* tooltip_text, size_t buffer_size);
void on_wifi_clicked(GtkWidget *widget, gpointer data);
gboolean on_wifi_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean on_wifi_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean wifi_tooltip_update_timer(gpointer data);
gboolean is_wifi_connected();
void apply_wifi_module_css(GtkCssProvider *provider);

// Helper function to get the container widget
GtkWidget* wifi_module_get_container(WiFiModule* wifi);

#endif // WIFI_MODULE_H
