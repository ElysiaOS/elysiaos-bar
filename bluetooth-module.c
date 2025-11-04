#include "bluetooth-module.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// External scaling functions from battery-bar.c
extern int scale_size(int size);
extern double screen_scale_factor;

// Function to get bluetooth icon path
const char* get_bluetooth_icon_path() {
    static char path[256];
    const char* home = getenv("HOME");
    if (!home) return NULL;
    snprintf(path, sizeof(path), "%s/.icons/ElysiaOS/Other/bluetooth.png", home);
    return path;
}

// Get bluetooth status and connected device info
void get_bluetooth_info(BluetoothModule* bluetooth) {
    bluetooth->is_on = FALSE;
    bluetooth->is_connected = FALSE;
    strcpy(bluetooth->device_name, "None");
    
    // Check if bluetooth is powered on
    FILE* fp = popen("bluetoothctl show 2>/dev/null | grep 'Powered:' | awk '{print $2}'", "r");
    if (fp) {
        char powered[16];
        if (fgets(powered, sizeof(powered), fp) != NULL) {
            powered[strcspn(powered, "\n")] = 0;
            bluetooth->is_on = (strcmp(powered, "yes") == 0);
        }
        pclose(fp);
    }
    
    // If bluetooth is on, check for connected devices
    if (bluetooth->is_on) {
        fp = popen("bluetoothctl devices Connected 2>/dev/null | head -1", "r");
        if (fp) {
            char line[256];
            if (fgets(line, sizeof(line), fp) != NULL && strlen(line) > 1) {
                bluetooth->is_connected = TRUE;
                
                // Parse device name from line like "Device XX:XX:XX:XX:XX:XX DeviceName"
                char* name_start = strrchr(line, ' ');
                if (name_start) {
                    name_start++; // Skip the space
                    name_start[strcspn(name_start, "\n")] = 0;
                    strncpy(bluetooth->device_name, name_start, sizeof(bluetooth->device_name) - 1);
                    bluetooth->device_name[sizeof(bluetooth->device_name) - 1] = '\0';
                }
            }
            pclose(fp);
        }
    }
}

// Get bluetooth tooltip info
void get_bluetooth_tooltip_info(BluetoothModule* bluetooth, char* tooltip_text, size_t buffer_size) {
    time_t current_time = time(NULL);
    
    // Update cache every 2 seconds
    if (current_time - bluetooth->last_tooltip_update >= 2) {
        char bluetooth_info[512];
        
        if (!bluetooth->is_on) {
            snprintf(bluetooth_info, sizeof(bluetooth_info), "Bluetooth: OFF");
        } else if (!bluetooth->is_connected) {
            snprintf(bluetooth_info, sizeof(bluetooth_info), "Bluetooth: ON\nStatus: Disconnected");
        } else {
            snprintf(bluetooth_info, sizeof(bluetooth_info), "Bluetooth: ON\nStatus: Connected\nDevice: %s", bluetooth->device_name);
        }
        
        strncpy(bluetooth->cached_tooltip, bluetooth_info, sizeof(bluetooth->cached_tooltip) - 1);
        bluetooth->cached_tooltip[sizeof(bluetooth->cached_tooltip) - 1] = '\0';
        bluetooth->last_tooltip_update = current_time;
    }
    
    strncpy(tooltip_text, bluetooth->cached_tooltip, buffer_size - 1);
    tooltip_text[buffer_size - 1] = '\0';
}

// Update bluetooth display
void update_bluetooth_display(BluetoothModule* bluetooth) {
    if (!bluetooth) return;
    
    get_bluetooth_info(bluetooth);
    
    // Display text: "ON" if bluetooth is on and connected, "OFF" otherwise
    if (bluetooth->is_on && bluetooth->is_connected) {
        strcpy(bluetooth->bluetooth_text, "ON");
    } else {
        strcpy(bluetooth->bluetooth_text, "OFF");
    }
    
    // Update icon
    const char* icon_path = get_bluetooth_icon_path();
    if (access(icon_path, F_OK) == 0) {
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, scale_size(25), scale_size(25), TRUE, NULL);
        if (pixbuf) {
            gtk_image_set_from_pixbuf(GTK_IMAGE(bluetooth->bluetooth_icon), pixbuf);
            g_object_unref(pixbuf);
        }
    }
    
    // Update label
    gtk_label_set_text(GTK_LABEL(bluetooth->bluetooth_label), bluetooth->bluetooth_text);
}

// Bluetooth click handler
void on_bluetooth_clicked(GtkWidget *widget, gpointer data) {
    BluetoothModule* bluetooth = (BluetoothModule*)data;
    printf("Bluetooth module clicked! Status: %s\n", bluetooth->bluetooth_text);
    g_spawn_command_line_async("elysia-widget-daemon --bluetooth-control", NULL);
}

// Bluetooth hover enter callback
gboolean on_bluetooth_hover_enter(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    BluetoothModule* bluetooth = (BluetoothModule*)data;
    if (event->type == GDK_ENTER_NOTIFY) {
        bluetooth->tooltip_active = TRUE;
        
        // Update tooltip immediately
        char tooltip_text[512];
        get_bluetooth_tooltip_info(bluetooth, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(bluetooth->bluetooth_container, tooltip_text);
        
        // Start tooltip update timer (every 2 seconds)
        if (bluetooth->tooltip_update_timer == 0) {
            bluetooth->tooltip_update_timer = g_timeout_add_seconds(2, bluetooth_tooltip_update_timer, bluetooth);
        }
    }
    return FALSE;
}

// Bluetooth hover leave callback
gboolean on_bluetooth_hover_leave(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    BluetoothModule* bluetooth = (BluetoothModule*)data;
    if (event->type == GDK_LEAVE_NOTIFY) {
        bluetooth->tooltip_active = FALSE;
        
        // Stop tooltip update timer
        if (bluetooth->tooltip_update_timer > 0) {
            g_source_remove(bluetooth->tooltip_update_timer);
            bluetooth->tooltip_update_timer = 0;
        }
    }
    return FALSE;
}

// Bluetooth tooltip update timer
gboolean bluetooth_tooltip_update_timer(gpointer data) {
    BluetoothModule* bluetooth = (BluetoothModule*)data;
    if (bluetooth->tooltip_active) {
        char tooltip_text[512];
        get_bluetooth_tooltip_info(bluetooth, tooltip_text, sizeof(tooltip_text));
        gtk_widget_set_tooltip_text(bluetooth->bluetooth_container, tooltip_text);
        return TRUE; // Continue timer
    }
    return FALSE; // Stop timer
}

// Create bluetooth module
BluetoothModule* create_bluetooth_module() {
    BluetoothModule* bluetooth = g_malloc0(sizeof(BluetoothModule));
    
    // Create container button
    bluetooth->bluetooth_container = gtk_button_new();
    gtk_widget_set_name(bluetooth->bluetooth_container, "bluetooth-container");
    gtk_widget_set_halign(bluetooth->bluetooth_container, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(bluetooth->bluetooth_container, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(bluetooth->bluetooth_container, FALSE);
    gtk_widget_set_sensitive(bluetooth->bluetooth_container, TRUE);
    
    // Create inner box for icon and label (identical to brightness module)
    GtkWidget *inner_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, scale_size(8));
    gtk_widget_set_halign(inner_box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(inner_box, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(bluetooth->bluetooth_container), inner_box);
    
    // Create bluetooth icon
    bluetooth->bluetooth_icon = gtk_image_new();
    gtk_widget_set_name(bluetooth->bluetooth_icon, "bluetooth-icon");
    gtk_widget_set_size_request(bluetooth->bluetooth_icon, scale_size(25), scale_size(25));
    gtk_box_pack_start(GTK_BOX(inner_box), bluetooth->bluetooth_icon, FALSE, FALSE, 0);
    
    // Create bluetooth label
    bluetooth->bluetooth_label = gtk_label_new("OFF");
    gtk_widget_set_name(bluetooth->bluetooth_label, "bluetooth-label");
    gtk_box_pack_start(GTK_BOX(inner_box), bluetooth->bluetooth_label, FALSE, FALSE, 0);
    
    // Initialize state
    bluetooth->is_on = FALSE;
    bluetooth->is_connected = FALSE;
    strcpy(bluetooth->device_name, "None");
    strcpy(bluetooth->bluetooth_text, "OFF");
    bluetooth->bluetooth_update_timer = 0;
    bluetooth->tooltip_update_timer = 0;
    bluetooth->tooltip_active = FALSE;
    strcpy(bluetooth->cached_tooltip, "Bluetooth Information\nLoading...");
    bluetooth->last_tooltip_update = 0;
    
    // Connect signals
    g_signal_connect(bluetooth->bluetooth_container, "clicked", G_CALLBACK(on_bluetooth_clicked), bluetooth);
    g_signal_connect(bluetooth->bluetooth_container, "enter-notify-event", G_CALLBACK(on_bluetooth_hover_enter), bluetooth);
    g_signal_connect(bluetooth->bluetooth_container, "leave-notify-event", G_CALLBACK(on_bluetooth_hover_leave), bluetooth);
    
    // Set initial tooltip
    gtk_widget_set_tooltip_text(bluetooth->bluetooth_container, "Bluetooth Information\nLoading...");
    
    return bluetooth;
}

// Cleanup bluetooth module
void cleanup_bluetooth_module(BluetoothModule* bluetooth) {
    if (!bluetooth) return;
    
    if (bluetooth->bluetooth_update_timer > 0) {
        g_source_remove(bluetooth->bluetooth_update_timer);
    }
    if (bluetooth->tooltip_update_timer > 0) {
        g_source_remove(bluetooth->tooltip_update_timer);
    }
    g_free(bluetooth);
}

// Helper function to get the container widget
GtkWidget* bluetooth_module_get_container(BluetoothModule* bluetooth) {
    if (!bluetooth) return NULL;
    return bluetooth->bluetooth_container;
}


// Timer callback
gboolean bluetooth_update_timer(gpointer data) {
    BluetoothModule* bluetooth = (BluetoothModule*)data;
    update_bluetooth_display(bluetooth);
    return TRUE; // Continue timer
}

