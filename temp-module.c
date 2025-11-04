// Temperature Module for Battery Bar
// Compile with: gcc -c temp-module.c `pkg-config --cflags --libs gtk+-3.0`

#include "temp-module.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

// External scaling functions from battery-bar.c
extern int scale_size(int size);
extern double screen_scale_factor;

// Temperature module implementation

// Function to get temperature icon path
const char* get_temp_icon_path(int temperature) {
    static char path[256];
    const char* home = g_get_home_dir();
    
    int icon_num = 1; // Default to temp1.png
    if (temperature >= 75) {
        icon_num = 2; // temp2.png for 75-100+
    }
    
    snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/temp%d.png", home, icon_num);
    return path;
}

// Get current CPU temperature
int get_current_temperature() {
    FILE* fp = popen("sensors | grep -m 1 '^CPU:' | awk '{print $2}' | sed 's/+//g' | sed 's/°C//g'", "r");
    if (!fp) return 0;
    
    int temperature = 0;
    if (fscanf(fp, "%d", &temperature) != 1) {
        temperature = 0;
    }
    
    pclose(fp);
    return temperature;
}

// Get temperature text for display
void get_temp_text(char* temp_text) {
    int temperature = get_current_temperature();
    snprintf(temp_text, 32, "%d°C", temperature);
}

// Get comprehensive temperature information for tooltip (with caching)
void get_temp_tooltip_info(TemperatureModule* temp, char* tooltip_text, size_t buffer_size) {
    time_t now = time(NULL);
    
    // Only update tooltip data every 5 seconds to reduce lag
    if (now - temp->last_tooltip_update >= 5) {
        // Execute the user's temperature script
        FILE* fp = popen("~/.config/hypr/Scripts/temps.sh", "r");
        if (!fp) {
            strcpy(temp->cached_tooltip, "Temperature Information\nUnable to get temperature data");
        } else {
            char json_output[1024];
            if (fgets(json_output, sizeof(json_output), fp) != NULL) {
                // Parse JSON to extract tooltip
                char* tooltip_start = strstr(json_output, "\"tooltip\": \"");
                if (tooltip_start) {
                    tooltip_start += 12; // Skip "tooltip": "
                    char* tooltip_end = strstr(tooltip_start, "\"");
                    if (tooltip_end) {
                        int tooltip_len = tooltip_end - tooltip_start;
                        if (tooltip_len < sizeof(temp->cached_tooltip)) {
                            strncpy(temp->cached_tooltip, tooltip_start, tooltip_len);
                            temp->cached_tooltip[tooltip_len] = '\0';
                            
                            // Replace \\n with actual newlines
                            char* pos = temp->cached_tooltip;
                            while ((pos = strstr(pos, "\\n")) != NULL) {
                                *pos = '\n';
                                memmove(pos + 1, pos + 2, strlen(pos + 2) + 1);
                                pos++;
                            }
                        } else {
                            strcpy(temp->cached_tooltip, "Temperature Information\nData too long to display");
                        }
                    } else {
                        strncpy(temp->cached_tooltip, tooltip_start, sizeof(temp->cached_tooltip) - 1);
                        temp->cached_tooltip[sizeof(temp->cached_tooltip) - 1] = '\0';
                    }
                } else {
                    strcpy(temp->cached_tooltip, "Temperature Information\nUnable to parse temperature data");
                }
            } else {
                strcpy(temp->cached_tooltip, "Temperature Information\nUnable to get temperature data");
            }
            pclose(fp);
        }
        temp->last_tooltip_update = now;
    }
    
    // Return cached tooltip
    strncpy(tooltip_text, temp->cached_tooltip, buffer_size - 1);
    tooltip_text[buffer_size - 1] = '\0';
}

// Timer callback for updating temperature module
gboolean temp_update_timer(gpointer data) {
    TemperatureModule *temp = (TemperatureModule *)data;
    update_temp_display(temp);
    return TRUE; // Continue timer
}

// Update temperature display
void update_temp_display(TemperatureModule* temp) {
    if (!temp) return;
    
    // Get temperature
    temp->temperature = get_current_temperature();
    
    // Get temperature text
    get_temp_text(temp->temp_text);
    
    // Update icon - use temp1.png for 0-74, temp2.png for 75+
    int icon_num = (temp->temperature >= 75) ? 2 : 1;
    
    const char* icon_path = get_temp_icon_path(temp->temperature);
    if (access(icon_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(25), scale_size(25), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(temp->temp_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
    
    // Update label
    gtk_label_set_text(GTK_LABEL(temp->temp_label), temp->temp_text);
}

// Temperature click handler
void on_temp_clicked(GtkWidget *widget, gpointer data) {
    TemperatureModule* temp = (TemperatureModule*)data;
    printf("Temperature module clicked! Temperature: %d°C\n", temp->temperature);
    // You can add functionality here, like opening system monitor
    // g_spawn_command_line_async("gnome-system-monitor", NULL);
}

// Temperature button press handler (for right-click)
gboolean on_temp_button_press(GtkWidget *widget, GdkEventButton *event, gpointer data) {
    TemperatureModule* temp = (TemperatureModule*)data;
    
    // Check if it's a right-click (button 3)
    if (event->button == 3) {
        printf("Temperature module right-clicked! Opening btop...\n");
        // Launch kitty btop
        g_spawn_command_line_async("kitty btop", NULL);
        return TRUE;
    }
    
    return FALSE;
}

// Temperature tooltip update timer
gboolean temp_tooltip_update_timer(gpointer data) {
    TemperatureModule* temp = (TemperatureModule*)data;
    if (temp->tooltip_active) {
        char tooltip_text[512];
        get_temp_tooltip_info(temp, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(temp->temp_container, tooltip_text);
        return TRUE; // Continue timer
    }
    return FALSE; // Stop timer
}

// Temperature hover enter handler for tooltip updates
gboolean on_temp_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    TemperatureModule* temp = (TemperatureModule*)data;
    if (event->type == GDK_ENTER_NOTIFY) {
        temp->tooltip_active = TRUE;
        
        // Update tooltip immediately
        char tooltip_text[512];
        get_temp_tooltip_info(temp, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(temp->temp_container, tooltip_text);
        
        // Start tooltip update timer (every 3 seconds)
        if (temp->tooltip_update_timer == 0) {
            temp->tooltip_update_timer = g_timeout_add_seconds(3, temp_tooltip_update_timer, temp);
        }
    }
    return FALSE;
}

// Temperature hover leave handler
gboolean on_temp_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    TemperatureModule* temp = (TemperatureModule*)data;
    if (event->type == GDK_LEAVE_NOTIFY) {
        temp->tooltip_active = FALSE;
        
        // Stop tooltip update timer
        if (temp->tooltip_update_timer > 0) {
            g_source_remove(temp->tooltip_update_timer);
            temp->tooltip_update_timer = 0;
        }
    }
    return FALSE;
}

// Create temperature module
TemperatureModule* create_temp_module() {
    TemperatureModule *temp = g_malloc0(sizeof(TemperatureModule));
    
    // Create temperature container as a button (like WiFi module)
    temp->temp_container = gtk_button_new();
    gtk_widget_set_name(temp->temp_container, "temp-container");
    gtk_widget_set_halign(temp->temp_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(temp->temp_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(temp->temp_container, FALSE);
    gtk_widget_set_sensitive(temp->temp_container, TRUE);
    
    // Create inner horizontal box for icon and label
    GtkWidget *temp_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_container_add(GTK_CONTAINER(temp->temp_container), temp_hbox);
    
    // Create temperature icon
    temp->temp_icon = gtk_image_new();
    gtk_widget_set_name(temp->temp_icon, "temp-icon");
    gtk_box_pack_start(GTK_BOX(temp_hbox), temp->temp_icon, FALSE, FALSE, 0);
    
    // Create temperature label
    temp->temp_label = gtk_label_new("0°C");
    gtk_widget_set_name(temp->temp_label, "temp-label");
    gtk_box_pack_start(GTK_BOX(temp_hbox), temp->temp_label, FALSE, FALSE, 0);
    
    // Initialize temperature data
    temp->temperature = 0;
    temp->tooltip_update_timer = 0;
    temp->tooltip_active = FALSE;
    strcpy(temp->cached_tooltip, "Temperature Information\nLoading...");
    temp->last_tooltip_update = 0;
    
    // Connect signals
    g_signal_connect(temp->temp_container, "clicked", G_CALLBACK(on_temp_clicked), temp);
    g_signal_connect(temp->temp_container, "button-press-event", G_CALLBACK(on_temp_button_press), temp);
    g_signal_connect(temp->temp_container, "enter-notify-event", G_CALLBACK(on_temp_hover_enter), temp);
    g_signal_connect(temp->temp_container, "leave-notify-event", G_CALLBACK(on_temp_hover_leave), temp);
    
    // Set initial tooltip
    gtk_widget_set_tooltip_text(temp->temp_container, "Temperature Information\nLoading...");
    
    return temp;
}

// Cleanup function for temperature module
void cleanup_temp_module(TemperatureModule *temp) {
    if (!temp) return;
    if (temp->temp_update_timer > 0) {
        g_source_remove(temp->temp_update_timer);
    }
    if (temp->tooltip_update_timer > 0) {
        g_source_remove(temp->tooltip_update_timer);
    }
    g_free(temp);
}

// Helper function to get the container widget
GtkWidget* temp_module_get_container(TemperatureModule* temp) {
    if (!temp) return NULL;
    return temp->temp_container;
}

// Apply temperature module CSS styling
void apply_temp_module_css(GtkCssProvider *provider) {
    const char *temp_css = 
        "#temp-container {"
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
        "#temp-container:hover {"
        "    background-color: rgba(254, 208, 244, 0.8);"
        "    background: rgba(254, 208, 244, 0.8);"
        "    border: none;"
        "    box-shadow: 0 4px 8px rgba(0, 0, 0, 0.1);"
        "    border-radius: 21px;"
        "    transform: scale(1.05);"
        "}"
        "#temp-container:active {"
        "    background-color: rgba(255, 255, 255, 0.3);"
        "    background: rgba(255, 255, 255, 0.3);"
        "    border: none;"
        "    box-shadow: 0 2px 4px rgba(0, 0, 0, 0.2);"
        "    border-radius: 20px;"
        "    transform: scale(0.98);"
        "}"
        "#temp-icon {"
        "    background-color: transparent;"
        "    background: transparent;"
        "}"
        "#temp-label {"
        "    color: #ffffff;"
        "    font-family: 'ElysiaOSNew12', 'DejaVu Sans', sans-serif;"
        "    font-size: 11px;"
        "    font-weight: bold;"
        "    text-shadow: 1px 1px 2px #fd84cb;"
        "    margin: 0;"
        "    padding: 0;"
        "    margin-left: 4px;"
        "}";
    
    gtk_css_provider_load_from_data(provider, temp_css, -1, NULL);
}
