#ifndef BLUETOOTH_MODULE_H
#define BLUETOOTH_MODULE_H

#include <gtk/gtk.h>

typedef struct {
    GtkWidget *bluetooth_container;
    GtkWidget *bluetooth_icon;
    GtkWidget *bluetooth_label;
    
    gboolean is_on;
    gboolean is_connected;
    char device_name[128];
    char bluetooth_text[32];
    char cached_tooltip[512];
    
    guint bluetooth_update_timer;
    guint tooltip_update_timer;
    gboolean tooltip_active;
    time_t last_tooltip_update;
} BluetoothModule;

// Create and initialize the bluetooth module
BluetoothModule* create_bluetooth_module();

// Update the bluetooth display
void update_bluetooth_display(BluetoothModule* bluetooth);

// Get bluetooth tooltip info
void get_bluetooth_tooltip_info(BluetoothModule* bluetooth, char* tooltip_text, size_t buffer_size);

// Cleanup the bluetooth module
void cleanup_bluetooth_module(BluetoothModule* bluetooth);

// Timer callback for updating bluetooth
gboolean bluetooth_update_timer(gpointer data);

// Helper function to get the container widget
GtkWidget* bluetooth_module_get_container(BluetoothModule* bluetooth);



// Bluetooth tooltip update timer
gboolean bluetooth_tooltip_update_timer(gpointer data);

#endif // BLUETOOTH_MODULE_H

