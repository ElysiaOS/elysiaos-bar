#ifndef WINDOW_MODULE_H
#define WINDOW_MODULE_H

#include <gtk/gtk.h>
#include <glib.h>
#include <time.h>

// Window module structure
typedef struct {
    GtkWidget *window_container;
    GtkWidget *window_icon;
    GtkWidget *window_label;
    char window_title[64];
    char app_name[32];
    char window_class[32];
    guint window_update_timer;
    guint tooltip_update_timer;
    gboolean tooltip_active;
} WindowModule;

// Window module function declarations
WindowModule* create_window_module();
void cleanup_window_module(WindowModule *window);
void update_window_display(WindowModule* window);
gboolean window_update_timer(gpointer data);
void get_active_window_info(WindowModule* window);
void get_window_tooltip_info(char* tooltip_text, size_t buffer_size, WindowModule* window);
void on_window_clicked(GtkWidget *widget, gpointer data);
gboolean on_window_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean on_window_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data);
gboolean window_tooltip_update_timer(gpointer data);
void apply_window_module_css(GtkCssProvider *provider);

// Icon system functions
GdkPixbuf* get_app_icon_pixbuf(const char* app_name);

// Helper function to get the container widget
GtkWidget* window_module_get_container(WindowModule* window);

#endif // WINDOW_MODULE_H
