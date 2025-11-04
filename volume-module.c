// Volume Module for Battery Bar
// Compile with: gcc -c volume-module.c `pkg-config --cflags --libs gtk+-3.0`

#include "volume-module.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

// External scaling functions from battery-bar.c
extern int scale_size(int size);
extern double screen_scale_factor;

// Volume module implementation

// Function to get volume icon path
const char* get_volume_icon_path() {
    static char path[256];
    const char* home = getenv("HOME");
    if (!home) return NULL;
    snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/volume.png", home);
    return path;
}

// Get current volume percentage
int get_current_volume() {
    FILE *fp = popen("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null | grep -o '[0-9]*%' | head -1 | sed 's/%//'", "r");
    if (fp == NULL) {
        return 0;
    }
    
    int volume = 0;
    if (fscanf(fp, "%d", &volume) != 1) {
        volume = 0;
    }
    
    pclose(fp);
    return volume;
}

// Get volume text
void get_volume_text(char* volume_text) {
    int volume = get_current_volume();
    snprintf(volume_text, 32, "%d%%", volume);
}

// Get volume tooltip info
void get_volume_tooltip_info(VolumeModule* volume, char* tooltip_text, size_t buffer_size) {
    time_t current_time = time(NULL);
    
    // Update cache every 2 seconds
    if (current_time - volume->last_tooltip_update >= 2) {
        FILE *fp = popen("pactl get-sink-volume @DEFAULT_SINK@", "r");
        if (fp != NULL) {
            char line[256];
            char volume_info[256] = "Volume Information\n";
            
            while (fgets(line, sizeof(line), fp)) {
                // Parse volume information
                if (strstr(line, "Volume:") != NULL) {
                    strcat(volume_info, line);
                }
            }
            
            pclose(fp);
            strncpy(volume->cached_tooltip, volume_info, sizeof(volume->cached_tooltip) - 1);
            volume->cached_tooltip[sizeof(volume->cached_tooltip) - 1] = '\0';
            volume->last_tooltip_update = current_time;
        }
    }
    
    strncpy(tooltip_text, volume->cached_tooltip, buffer_size - 1);
    tooltip_text[buffer_size - 1] = '\0';
}

// Volume update timer
gboolean volume_update_timer(gpointer data) {
    VolumeModule* volume = (VolumeModule*)data;
    update_volume_display(volume);
    return TRUE; // Continue timer
}

// Update volume display
void update_volume_display(VolumeModule* volume) {
    if (!volume) return;
    
    volume->volume_percentage = get_current_volume();
    get_volume_text(volume->volume_text);
    
    // Update icon
    const char* icon_path = get_volume_icon_path();
    if (access(icon_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(25), scale_size(25), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(volume->volume_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
    
    // Update label
    gtk_label_set_text(GTK_LABEL(volume->volume_label), volume->volume_text);
}

// Volume click handler
void on_volume_clicked(GtkWidget *widget, gpointer data) {
    VolumeModule* volume = (VolumeModule*)data;
    printf("Volume module clicked! Volume: %d%%\n", volume->volume_percentage);
    // Launch volume control
    g_spawn_command_line_async("elysia-widget-daemon --volume-control", NULL);
}

// Volume scroll event handler
gboolean on_volume_scroll_event(GtkWidget *widget, GdkEventScroll *event, gpointer data) {
    VolumeModule* volume = (VolumeModule*)data;
    
    // Check scroll direction
    if (event->direction == GDK_SCROLL_UP) {
        g_spawn_command_line_async("elysia-widget-daemon --volume up", NULL);
        // Immediate update after volume change
        g_timeout_add(100, (GSourceFunc)update_volume_display, volume);
    } else if (event->direction == GDK_SCROLL_DOWN) {
        g_spawn_command_line_async("elysia-widget-daemon --volume down", NULL);
        // Immediate update after volume change
        g_timeout_add(100, (GSourceFunc)update_volume_display, volume);
    } else if (event->direction == GDK_SCROLL_SMOOTH) {
        // Handle smooth scrolling
        if (event->delta_y < 0) {
            g_spawn_command_line_async("elysia-widget-daemon --volume up", NULL);
            // Immediate update after volume change
            g_timeout_add(100, (GSourceFunc)update_volume_display, volume);
        } else if (event->delta_y > 0) {
            g_spawn_command_line_async("elysia-widget-daemon --volume down", NULL);
            // Immediate update after volume change
            g_timeout_add(100, (GSourceFunc)update_volume_display, volume);
        }
    }
    
    return TRUE; // Event handled
}

// Volume tooltip update timer
gboolean volume_tooltip_update_timer(gpointer data) {
    VolumeModule* volume = (VolumeModule*)data;
    if (volume->tooltip_active) {
        char tooltip_text[512];
        get_volume_tooltip_info(volume, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(volume->volume_container, tooltip_text);
        return TRUE; // Continue timer
    }
    return FALSE; // Stop timer
}

// Volume hover enter handler
gboolean on_volume_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    VolumeModule* volume = (VolumeModule*)data;
    if (event->type == GDK_ENTER_NOTIFY) {
        volume->tooltip_active = TRUE;
        
        // Update tooltip immediately
        char tooltip_text[512];
        get_volume_tooltip_info(volume, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(volume->volume_container, tooltip_text);
        
        // Start tooltip update timer (every 2 seconds)
        if (volume->tooltip_update_timer == 0) {
            volume->tooltip_update_timer = g_timeout_add_seconds(2, volume_tooltip_update_timer, volume);
        }
    }
    return FALSE;
}

// Volume hover leave handler
gboolean on_volume_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    VolumeModule* volume = (VolumeModule*)data;
    if (event->type == GDK_LEAVE_NOTIFY) {
        volume->tooltip_active = FALSE;
        
        // Stop tooltip update timer
        if (volume->tooltip_update_timer > 0) {
            g_source_remove(volume->tooltip_update_timer);
            volume->tooltip_update_timer = 0;
        }
    }
    return FALSE;
}

// Create volume module
VolumeModule* create_volume_module() {
    VolumeModule* volume = g_malloc0(sizeof(VolumeModule));
    
    // Create container button
    volume->volume_container = gtk_button_new();
    gtk_widget_set_name(volume->volume_container, "volume-container");
    gtk_widget_set_halign(volume->volume_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(volume->volume_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(volume->volume_container, FALSE);
    gtk_widget_set_sensitive(volume->volume_container, TRUE);
    
    // Enable scroll events
    gtk_widget_add_events(volume->volume_container, GDK_SCROLL_MASK);
    
    // Create inner box for icon and label
    GtkWidget *inner_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_halign(inner_box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(inner_box, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(volume->volume_container), inner_box);
    
    // Create volume icon
    volume->volume_icon = gtk_image_new();
    gtk_widget_set_name(volume->volume_icon, "volume-icon");
    gtk_widget_set_size_request(volume->volume_icon, scale_size(25), scale_size(25));
    gtk_box_pack_start(GTK_BOX(inner_box), volume->volume_icon, FALSE, FALSE, 0);
    
    // Create volume label
    volume->volume_label = gtk_label_new("0%");
    gtk_widget_set_name(volume->volume_label, "volume-label");
    gtk_box_pack_start(GTK_BOX(inner_box), volume->volume_label, FALSE, FALSE, 0);
    
    // Initialize state
    volume->volume_percentage = 0;
    strcpy(volume->volume_text, "0%");
    volume->volume_update_timer = 0;
    volume->tooltip_update_timer = 0;
    volume->tooltip_active = FALSE;
    strcpy(volume->cached_tooltip, "Volume Information\nLoading...");
    volume->last_tooltip_update = 0;
    
    // Connect signals
    g_signal_connect(volume->volume_container, "clicked", G_CALLBACK(on_volume_clicked), volume);
    g_signal_connect(volume->volume_container, "scroll-event", G_CALLBACK(on_volume_scroll_event), volume);
    g_signal_connect(volume->volume_container, "enter-notify-event", G_CALLBACK(on_volume_hover_enter), volume);
    g_signal_connect(volume->volume_container, "leave-notify-event", G_CALLBACK(on_volume_hover_leave), volume);
    
    // Set initial tooltip
    gtk_widget_set_tooltip_text(volume->volume_container, "Volume Information\nLoading...");
    
    return volume;
}

// Cleanup volume module
void cleanup_volume_module(VolumeModule* volume) {
    if (!volume) return;
    
    if (volume->volume_update_timer > 0) {
        g_source_remove(volume->volume_update_timer);
    }
    if (volume->tooltip_update_timer > 0) {
        g_source_remove(volume->tooltip_update_timer);
    }
    g_free(volume);
}

// Helper function to get the container widget
GtkWidget* volume_module_get_container(VolumeModule* volume) {
    if (!volume) return NULL;
    return volume->volume_container;
}

// Apply volume module CSS styling
void apply_volume_module_css(GtkCssProvider *provider) {
    const char *volume_css = 
        "#volume-container {"
        "    background-color: transparent;"
        "    background: transparent;"
        "    border: none;"
        "    box-shadow: none;"
        "    border-radius: 20px;"
        "    padding: 4px 8px;"
        "    margin-left: 10px;"
        "    margin-right: 0px;"
        "    margin-bottom: 13px;"
        "    transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);"
        "    transform: scale(1);"
        "}"
        "#volume-container:hover {"
        "    background-color: rgba(254, 208, 244, 0.8);"
        "    background: rgba(254, 208, 244, 0.8);"
        "    border: none;"
        "    box-shadow: 0 4px 8px rgba(0, 0, 0, 0.1);"
        "    border-radius: 21px;"
        "    transform: scale(1.05);"
        "}"
        "#volume-container:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 2px 4px rgba(0, 0, 0, 0.2);"
        "    border-radius: 20px;"
        "    transform: scale(0.98);"
        "}"
        "#volume-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#volume-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    text-shadow: 1px 1px 2px #fd84cb;"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-left: 4px;"
        "}";
    
    gtk_css_provider_load_from_data(provider, volume_css, -1, NULL);
}
