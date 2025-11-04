// Brightness Module for Battery Bar
// Compile with: gcc -c brightness-module.c `pkg-config --cflags --libs gtk+-3.0`

#include "brightness-module.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

// External scaling functions from battery-bar.c
extern int scale_size(int size);
extern double screen_scale_factor;

// Brightness module implementation

// Function to get brightness icon path
const char* get_brightness_icon_path() {
    static char path[256];
    const char* home = getenv("HOME");
    if (!home) return NULL;
    snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bright.png", home);
    return path;
}

// Get current brightness percentage
int get_current_brightness() {
    FILE *fp = popen("brightnessctl get 2>/dev/null", "r");
    if (fp == NULL) {
        return 0;
    }
    
    int brightness = 0;
    if (fscanf(fp, "%d", &brightness) != 1) {
        brightness = 0;
    }
    
    pclose(fp);
    
    // Get max brightness to calculate percentage
    FILE *fp_max = popen("brightnessctl max 2>/dev/null", "r");
    if (fp_max != NULL) {
        int max_brightness = 0;
        if (fscanf(fp_max, "%d", &max_brightness) == 1 && max_brightness > 0) {
            brightness = (brightness * 100) / max_brightness;
        }
        pclose(fp_max);
    }
    
    return brightness;
}

// Get brightness text
void get_brightness_text(char* brightness_text) {
    int brightness = get_current_brightness();
    snprintf(brightness_text, 32, "%d%%", brightness);
}

// Get brightness tooltip info
void get_brightness_tooltip_info(BrightnessModule* brightness, char* tooltip_text, size_t buffer_size) {
    time_t current_time = time(NULL);
    
    // Update cache every 2 seconds
    if (current_time - brightness->last_tooltip_update >= 2) {
        FILE *fp = popen("brightnessctl info 2>/dev/null", "r");
        if (fp != NULL) {
            char line[256];
            char brightness_info[256] = "Brightness Information\n";
            
            while (fgets(line, sizeof(line), fp)) {
                // Parse brightness information
                if (strstr(line, "Current brightness") != NULL || strstr(line, "Max brightness") != NULL) {
                    strcat(brightness_info, line);
                }
            }
            
            pclose(fp);
            strncpy(brightness->cached_tooltip, brightness_info, sizeof(brightness->cached_tooltip) - 1);
            brightness->cached_tooltip[sizeof(brightness->cached_tooltip) - 1] = '\0';
            brightness->last_tooltip_update = current_time;
        }
    }
    
    strncpy(tooltip_text, brightness->cached_tooltip, buffer_size - 1);
    tooltip_text[buffer_size - 1] = '\0';
}

// Brightness update timer
gboolean brightness_update_timer(gpointer data) {
    BrightnessModule* brightness = (BrightnessModule*)data;
    update_brightness_display(brightness);
    return TRUE; // Continue timer
}

// Update brightness display
void update_brightness_display(BrightnessModule* brightness) {
    if (!brightness) return;
    
    brightness->brightness_percentage = get_current_brightness();
    get_brightness_text(brightness->brightness_text);
    
    // Update icon
    const char* icon_path = get_brightness_icon_path();
    if (access(icon_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(25), scale_size(25), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(brightness->brightness_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
    
    // Update label
    gtk_label_set_text(GTK_LABEL(brightness->brightness_label), brightness->brightness_text);
}

// Brightness click handler
void on_brightness_clicked(GtkWidget *widget, gpointer data) {
    BrightnessModule* brightness = (BrightnessModule*)data;
    printf("Brightness module clicked! Brightness: %d%%\n", brightness->brightness_percentage);
    // Launch brightness control
    g_spawn_command_line_async("elysia-widget-daemon --brightness-control", NULL);
}

// Brightness scroll event handler
gboolean on_brightness_scroll_event(GtkWidget *widget, GdkEventScroll *event, gpointer data) {
    BrightnessModule* brightness = (BrightnessModule*)data;
    
    // Check scroll direction
    if (event->direction == GDK_SCROLL_UP) {
        g_spawn_command_line_async("elysia-widget-daemon --brightness up", NULL);
        // Immediate update after brightness change
        g_timeout_add(100, (GSourceFunc)update_brightness_display, brightness);
    } else if (event->direction == GDK_SCROLL_DOWN) {
        g_spawn_command_line_async("elysia-widget-daemon --brightness down", NULL);
        // Immediate update after brightness change
        g_timeout_add(100, (GSourceFunc)update_brightness_display, brightness);
    } else if (event->direction == GDK_SCROLL_SMOOTH) {
        // Handle smooth scrolling
        if (event->delta_y < 0) {
            g_spawn_command_line_async("elysia-widget-daemon --brightness up", NULL);
            // Immediate update after brightness change
            g_timeout_add(100, (GSourceFunc)update_brightness_display, brightness);
        } else if (event->delta_y > 0) {
            g_spawn_command_line_async("elysia-widget-daemon --brightness down", NULL);
            // Immediate update after brightness change
            g_timeout_add(100, (GSourceFunc)update_brightness_display, brightness);
        }
    }
    
    return TRUE; // Event handled
}

// Brightness tooltip update timer
gboolean brightness_tooltip_update_timer(gpointer data) {
    BrightnessModule* brightness = (BrightnessModule*)data;
    if (brightness->tooltip_active) {
        char tooltip_text[512];
        get_brightness_tooltip_info(brightness, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(brightness->brightness_container, tooltip_text);
        return TRUE; // Continue timer
    }
    return FALSE; // Stop timer
}

// Brightness hover enter handler
gboolean on_brightness_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    BrightnessModule* brightness = (BrightnessModule*)data;
    if (event->type == GDK_ENTER_NOTIFY) {
        brightness->tooltip_active = TRUE;
        
        // Update tooltip immediately
        char tooltip_text[512];
        get_brightness_tooltip_info(brightness, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(brightness->brightness_container, tooltip_text);
        
        // Start tooltip update timer (every 2 seconds)
        if (brightness->tooltip_update_timer == 0) {
            brightness->tooltip_update_timer = g_timeout_add_seconds(2, brightness_tooltip_update_timer, brightness);
        }
    }
    return FALSE;
}

// Brightness hover leave handler
gboolean on_brightness_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    BrightnessModule* brightness = (BrightnessModule*)data;
    if (event->type == GDK_LEAVE_NOTIFY) {
        brightness->tooltip_active = FALSE;
        
        // Stop tooltip update timer
        if (brightness->tooltip_update_timer > 0) {
            g_source_remove(brightness->tooltip_update_timer);
            brightness->tooltip_update_timer = 0;
        }
    }
    return FALSE;
}

// Create brightness module
BrightnessModule* create_brightness_module() {
    BrightnessModule* brightness = g_malloc0(sizeof(BrightnessModule));
    
    // Create container button
    brightness->brightness_container = gtk_button_new();
    gtk_widget_set_name(brightness->brightness_container, "brightness-container");
    gtk_widget_set_halign(brightness->brightness_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(brightness->brightness_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(brightness->brightness_container, FALSE);
    gtk_widget_set_sensitive(brightness->brightness_container, TRUE);
    
    // Enable scroll events
    gtk_widget_add_events(brightness->brightness_container, GDK_SCROLL_MASK);
    
    // Create inner box for icon and label
    GtkWidget *inner_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_halign(inner_box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(inner_box, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(brightness->brightness_container), inner_box);
    
    // Create brightness icon
    brightness->brightness_icon = gtk_image_new();
    gtk_widget_set_name(brightness->brightness_icon, "brightness-icon");
    gtk_widget_set_size_request(brightness->brightness_icon, scale_size(25), scale_size(25));
    gtk_box_pack_start(GTK_BOX(inner_box), brightness->brightness_icon, FALSE, FALSE, 0);
    
    // Create brightness label
    brightness->brightness_label = gtk_label_new("0%");
    gtk_widget_set_name(brightness->brightness_label, "brightness-label");
    gtk_box_pack_start(GTK_BOX(inner_box), brightness->brightness_label, FALSE, FALSE, 0);
    
    // Initialize state
    brightness->brightness_percentage = 0;
    strcpy(brightness->brightness_text, "0%");
    brightness->brightness_update_timer = 0;
    brightness->tooltip_update_timer = 0;
    brightness->tooltip_active = FALSE;
    strcpy(brightness->cached_tooltip, "Brightness Information\nLoading...");
    brightness->last_tooltip_update = 0;
    
    // Connect signals
    g_signal_connect(brightness->brightness_container, "clicked", G_CALLBACK(on_brightness_clicked), brightness);
    g_signal_connect(brightness->brightness_container, "scroll-event", G_CALLBACK(on_brightness_scroll_event), brightness);
    g_signal_connect(brightness->brightness_container, "enter-notify-event", G_CALLBACK(on_brightness_hover_enter), brightness);
    g_signal_connect(brightness->brightness_container, "leave-notify-event", G_CALLBACK(on_brightness_hover_leave), brightness);
    
    // Set initial tooltip
    gtk_widget_set_tooltip_text(brightness->brightness_container, "Brightness Information\nLoading...");
    
    return brightness;
}

// Cleanup brightness module
void cleanup_brightness_module(BrightnessModule* brightness) {
    if (!brightness) return;
    
    if (brightness->brightness_update_timer > 0) {
        g_source_remove(brightness->brightness_update_timer);
    }
    if (brightness->tooltip_update_timer > 0) {
        g_source_remove(brightness->tooltip_update_timer);
    }
    g_free(brightness);
}

// Helper function to get the container widget
GtkWidget* brightness_module_get_container(BrightnessModule* brightness) {
    if (!brightness) return NULL;
    return brightness->brightness_container;
}

// Apply brightness module CSS styling
void apply_brightness_module_css(GtkCssProvider *provider) {
    const char *brightness_css = 
        "#brightness-container {"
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
        "#brightness-container:hover {"
        "    background-color: rgba(254, 208, 244, 0.8);"
        "    background: rgba(254, 208, 244, 0.8);"
        "    border: none;"
        "    box-shadow: 0 4px 8px rgba(0, 0, 0, 0.1);"
        "    border-radius: 21px;"
        "    transform: scale(1.05);"
        "}"
        "#brightness-container:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 2px 4px rgba(0, 0, 0, 0.2);"
        "    border-radius: 20px;"
        "    transform: scale(0.98);"
        "}"
        "#brightness-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#brightness-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    text-shadow: 1px 1px 2px #fd84cb;"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-left: 4px;"
        "}";
    
    gtk_css_provider_load_from_data(provider, brightness_css, -1, NULL);
}
