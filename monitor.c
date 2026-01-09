/*
 * BVG Abfahrtsmonitor für Raspberry Pi
 * Strukturierter Aufbau ähnlich Python-Version
 */

#include <gtk/gtk.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <string.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// ============================================================================
// KONSTANTEN & KONFIGURATION
// ============================================================================

#define MAX_STATIONS 2
#define MAX_DEPARTURES 20
#define MAX_LINE_LEN 10
#define MAX_NAME_LEN 100
#define MAX_DIRECTION_LEN 100
#define REFRESH_INTERVAL 15  // Sekunden
#define MAX_OFFLINE_TIME 120 // Sekunden

// ============================================================================
// DATENSTRUKTUREN
// ============================================================================

typedef struct {
    char line[MAX_LINE_LEN];
    char direction[MAX_DIRECTION_LEN];
    int minutes;
    int delay;
    char platform[20];
    char product[20];
} Departure;

typedef struct {
    char type[20];
    char summary[256];
    char text[512];
} Disruption;

typedef struct {
    char id[20];
    char name[MAX_NAME_LEN];
    int walking_time;
    Departure departures[MAX_DEPARTURES];
    int departure_count;
    Disruption disruptions[5];
    int disruption_count;
} Station;

typedef struct {
    int width;
    int height;
    gboolean fullscreen;
    int refresh_interval;
    Station stations[MAX_STATIONS];
    int station_count;
} Config;

typedef struct {
    char *data;
    size_t size;
} MemoryStruct;

typedef struct {
    GtkWidget *window;
    GtkWidget *main_box;
    GtkWidget *status_label;
    GtkWidget *time_label;
    GtkWidget *status_icon_widget;  // NEU
    Config *config;
    time_t last_update;
    gboolean is_live;
    guint timer_id;
    guint clock_timer_id;
} MonitorApp;

// ============================================================================
// LOGGING
// ============================================================================

void log_info(const char *format, ...) {
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_buf[64];
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm_info);
    
    printf("[%s] INFO: ", time_buf);
    
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    
    printf("\n");
    fflush(stdout);
}

void log_error(const char *format, ...) {
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_buf[64];
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm_info);
    
    fprintf(stderr, "[%s] ERROR: ", time_buf);
    
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    
    fprintf(stderr, "\n");
    fflush(stderr);
}

// ============================================================================
// CURL CALLBACK
// ============================================================================

static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t realsize = size * nmemb;
    MemoryStruct *mem = (MemoryStruct *)userp;
    
    char *ptr = realloc(mem->data, mem->size + realsize + 1);
    if(!ptr) {
        log_error("realloc failed in write_callback");
        return 0;
    }
    
    mem->data = ptr;
    memcpy(&(mem->data[mem->size]), contents, realsize);
    mem->size += realsize;
    mem->data[mem->size] = 0;
    
    return realsize;
}

// ============================================================================
// BVG API CLIENT
// ============================================================================

int bvg_get_departures(const char *station_id, Departure *departures, int max_departures) {
    CURL *curl;
    CURLcode res;
    MemoryStruct chunk = {0};
    char url[512];
    int count = 0;
    
    snprintf(url, sizeof(url), 
             "https://v6.bvg.transport.rest/stops/%s/departures?duration=30", 
             station_id);
    
    curl = curl_easy_init();
    if(!curl) {
        log_error("curl_easy_init failed");
        return 0;
    }
    
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    
    res = curl_easy_perform(curl);
    
    if(res != CURLE_OK) {
        log_error("curl_easy_perform failed: %s", curl_easy_strerror(res));
        curl_easy_cleanup(curl);
        free(chunk.data);
        return 0;
    }
    
    // JSON parsen
    struct json_object *root = json_tokener_parse(chunk.data);
    if(!root) {
        log_error("json_tokener_parse failed");
        curl_easy_cleanup(curl);
        free(chunk.data);
        return 0;
    }
    
    struct json_object *departures_obj;
    if(json_object_object_get_ex(root, "departures", &departures_obj)) {
        int len = json_object_array_length(departures_obj);
        
        for(int i = 0; i < len && count < max_departures; i++) {
            struct json_object *dep = json_object_array_get_idx(departures_obj, i);
            if(!dep) continue;
            
            // Line
            struct json_object *line_obj;
            departures[count].product[0] = '\0';  // Default leerer String
            
            if(json_object_object_get_ex(dep, "line", &line_obj)) {
                struct json_object *line_name_obj;
                if(json_object_object_get_ex(line_obj, "name", &line_name_obj)) {
                    const char *line_name = json_object_get_string(line_name_obj);
                    strncpy(departures[count].line,
                           line_name ? line_name : "?", MAX_LINE_LEN-1);
                    departures[count].line[MAX_LINE_LEN-1] = '\0';
                }
                
                // Product Type extrahieren
                struct json_object *product_obj;
                if(json_object_object_get_ex(line_obj, "product", &product_obj)) {
                    const char *product = json_object_get_string(product_obj);
                    if(product) {
                        strncpy(departures[count].product, product, 19);
                        departures[count].product[19] = '\0';
                    }
                }
            }
            
            // Direction
            struct json_object *dir_obj;
            if(json_object_object_get_ex(dep, "direction", &dir_obj)) {
                const char *direction = json_object_get_string(dir_obj);
                strncpy(departures[count].direction,
                       direction ? direction : "Unbekannt", MAX_DIRECTION_LEN-1);
                departures[count].direction[MAX_DIRECTION_LEN-1] = '\0';
            }
            
            // When (Zeit in Minuten berechnen)
            struct json_object *when_obj;
            if(json_object_object_get_ex(dep, "when", &when_obj)) {
                const char *when_str = json_object_get_string(when_obj);
                if(when_str) {
                    // ISO8601 Timestamp parsen: "2024-01-15T14:30:00+01:00"
                    struct tm tm_when = {0};
                    char *result = strptime(when_str, "%Y-%m-%dT%H:%M:%S", &tm_when);
                    if(result) {
                        time_t departure_time = mktime(&tm_when);
                        time_t now = time(NULL);
                        int diff_seconds = (int)difftime(departure_time, now);
                        departures[count].minutes = (diff_seconds + 30) / 60; // Runden
                        if(departures[count].minutes < 0) {
                            departures[count].minutes = 0;
                        }
                    } else {
                        departures[count].minutes = 0;
                    }
                } else {
                    departures[count].minutes = 0;
                }
            } else {
                departures[count].minutes = 0;
            }
            
            // Delay
            departures[count].delay = 0;
            struct json_object *delay_obj;
            if(json_object_object_get_ex(dep, "delay", &delay_obj)) {
                int delay_sec = json_object_get_int(delay_obj);
                departures[count].delay = delay_sec / 60;
            }
            
            // Platform
            departures[count].platform[0] = '\0';
            struct json_object *platform_obj;
            if(json_object_object_get_ex(dep, "platform", &platform_obj)) {
                const char *platform = json_object_get_string(platform_obj);
                if(platform) {
                    strncpy(departures[count].platform, platform, 19);
                    departures[count].platform[19] = '\0';
                }
            }
            
            count++;
        }
    }
    
    json_object_put(root);
    curl_easy_cleanup(curl);
    free(chunk.data);
    
    return count;
}

// ============================================================================
// CONFIG LADEN
// ============================================================================

Config* load_config(const char *config_path) {
    Config *config = calloc(1, sizeof(Config));
    if(!config) return NULL;
    
    // Defaults
    config->width = 800;
    config->height = 480;
    config->fullscreen = FALSE;
    config->refresh_interval = REFRESH_INTERVAL;
    config->station_count = 0;
    
    FILE *fp = fopen(config_path, "r");
    if(!fp) {
        log_error("Config file not found: %s", config_path);
        free(config);
        return NULL;
    }
    
    // Datei lesen
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    
    char *json_str = malloc(fsize + 1);
    fread(json_str, 1, fsize, fp);
    json_str[fsize] = 0;
    fclose(fp);
    
    // JSON parsen
    struct json_object *root = json_tokener_parse(json_str);
    free(json_str);
    
    if(!root) {
        log_error("Failed to parse config JSON");
        free(config);
        return NULL;
    }
    
    // Display-Einstellungen
    struct json_object *val;
    if(json_object_object_get_ex(root, "displayWidth", &val)) {
        config->width = json_object_get_int(val);
    }
    if(json_object_object_get_ex(root, "displayHeight", &val)) {
        config->height = json_object_get_int(val);
    }
    if(json_object_object_get_ex(root, "fullscreen", &val)) {
        config->fullscreen = json_object_get_boolean(val);
    }
    if(json_object_object_get_ex(root, "refreshInterval", &val)) {
        config->refresh_interval = json_object_get_int(val);
    }
    
    // Stationen laden
    struct json_object *stations_obj;
    if(json_object_object_get_ex(root, "stations", &stations_obj)) {
        int len = json_object_array_length(stations_obj);
        
        for(int i = 0; i < len && i < MAX_STATIONS; i++) {
            struct json_object *station = json_object_array_get_idx(stations_obj, i);
            Station *s = &config->stations[config->station_count];
            
            struct json_object *id_obj, *name_obj, *walk_obj;
            
            if(json_object_object_get_ex(station, "id", &id_obj)) {
                strncpy(s->id, json_object_get_string(id_obj), 19);
                s->id[19] = '\0';
            }
            
            if(json_object_object_get_ex(station, "name", &name_obj)) {
                strncpy(s->name, json_object_get_string(name_obj), MAX_NAME_LEN-1);
                s->name[MAX_NAME_LEN-1] = '\0';
            }
            
            if(json_object_object_get_ex(station, "walkingTime", &walk_obj)) {
                s->walking_time = json_object_get_int(walk_obj);
            } else {
                s->walking_time = 0;
            }
            
            s->departure_count = 0;
            s->disruption_count = 0;
            
            config->station_count++;
        }
    }
    
    json_object_put(root);
    
    log_info("Config loaded: %d stations", config->station_count);
    return config;
}

// ============================================================================
// UI - DEPARTURE ROW
// ============================================================================

GtkWidget* create_departure_row(Departure *dep, int walking_time) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(box, 15);
    gtk_widget_set_margin_end(box, 15);
    gtk_widget_set_margin_top(box, 5);
    gtk_widget_set_margin_bottom(box, 5);
    
    // Verkehrsmitteltyp ermitteln und deutsche Bezeichnung
    const char *product_label = "";
    const char *bg_color = "#CC0000";  // Default: Rot
    
    if(strcmp(dep->product, "subway") == 0) {
        product_label = "U";
        bg_color = "#0066CC";  // Blau für U-Bahn
    } else if(strcmp(dep->product, "suburban") == 0) {
        product_label = "S";
        bg_color = "#00AA00";  // Grün für S-Bahn
    } else if(strcmp(dep->product, "bus") == 0) {
        product_label = "Bus";
        bg_color = "#AA00AA";  // Lila für Bus
    } else if(strcmp(dep->product, "tram") == 0) {
        product_label = "Tram";
        bg_color = "#CC0000";  // Rot für Tram
    } else if(strcmp(dep->product, "regional") == 0) {
        product_label = "RE";
        bg_color = "#CC0000";  // Rot für Regionalbahn
    } else if(strcmp(dep->product, "ferry") == 0) {
        product_label = "Fähre";
        bg_color = "#0088AA";  // Türkis für Fähre
    } else {
        product_label = dep->product[0] != '\0' ? dep->product : "?";
    }
    
    // Container für Linie - vertikale Box
    GtkWidget *line_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_size_request(line_vbox, 60, -1);
    
    // Product Label (klein, oben)
    GtkWidget *product_label_widget = gtk_label_new(product_label);
    gtk_label_set_xalign(GTK_LABEL(product_label_widget), 0.5);
    PangoAttrList *product_attrs = pango_attr_list_new();
    pango_attr_list_insert(product_attrs, pango_attr_scale_new(0.7));
    pango_attr_list_insert(product_attrs, pango_attr_weight_new(PANGO_WEIGHT_NORMAL));
    gtk_label_set_attributes(GTK_LABEL(product_label_widget), product_attrs);
    pango_attr_list_unref(product_attrs);
    gtk_box_pack_start(GTK_BOX(line_vbox), product_label_widget, FALSE, FALSE, 0);
    
    // Linie - mit Hintergrund
    GtkWidget *line_box = gtk_event_box_new();
    GtkWidget *line_label = gtk_label_new(dep->line);
    gtk_widget_set_size_request(line_label, 50, 30);
    gtk_container_add(GTK_CONTAINER(line_box), line_label);
    
    // CSS Provider für Hintergrundfarbe
    GtkCssProvider *css_provider = gtk_css_provider_new();
    char css[256];
    snprintf(css, sizeof(css), 
             "* { background-color: %s; color: white; border-radius: 4px; }", 
             bg_color);
    gtk_css_provider_load_from_data(css_provider, css, -1, NULL);
    
    GtkStyleContext *context = gtk_widget_get_style_context(line_box);
    gtk_style_context_add_provider(context,
                                   GTK_STYLE_PROVIDER(css_provider),
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css_provider);
    
    // Styling für Liniennummer
    PangoAttrList *line_attrs = pango_attr_list_new();
    pango_attr_list_insert(line_attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    pango_attr_list_insert(line_attrs, pango_attr_scale_new(1.2));
    gtk_label_set_attributes(GTK_LABEL(line_label), line_attrs);
    pango_attr_list_unref(line_attrs);
    
    gtk_box_pack_start(GTK_BOX(line_vbox), line_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), line_vbox, FALSE, FALSE, 0);
    
    // Richtung
    GtkWidget *dir_label = gtk_label_new(dep->direction);
    gtk_label_set_ellipsize(GTK_LABEL(dir_label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(dir_label, TRUE);
    gtk_label_set_xalign(GTK_LABEL(dir_label), 0);
    gtk_box_pack_start(GTK_BOX(box), dir_label, TRUE, TRUE, 0);
    
    // Zeit - vertikale Box für Hauptzeit + Delay
    GtkWidget *time_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(time_vbox, 80, -1);
    
    // Hauptzeit (Fahrplanzeit + Delay)
    int actual_time = dep->minutes + dep->delay;
    char time_str[20];
    snprintf(time_str, sizeof(time_str), "%d'", actual_time);
    
    GtkWidget *time_label = gtk_label_new(time_str);
    gtk_label_set_xalign(GTK_LABEL(time_label), 1);
    
    PangoAttrList *time_attrs = pango_attr_list_new();
    pango_attr_list_insert(time_attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    pango_attr_list_insert(time_attrs, pango_attr_scale_new(1.8));
    
    // Farbcodierung basierend auf Fußweg
    if(actual_time > walking_time) {
        // Grün: schaffst du locker
        pango_attr_list_insert(time_attrs, 
            pango_attr_foreground_new(0, 45000, 0));
    } else if(actual_time == walking_time) {
        // Gelb/Orange: genau knapp
        pango_attr_list_insert(time_attrs, 
            pango_attr_foreground_new(50000, 35000, 0));
    } else {
        // Rot: zu spät
        pango_attr_list_insert(time_attrs, 
            pango_attr_foreground_new(50000, 0, 0));
    }
    
    gtk_label_set_attributes(GTK_LABEL(time_label), time_attrs);
    pango_attr_list_unref(time_attrs);
    
    gtk_box_pack_start(GTK_BOX(time_vbox), time_label, FALSE, FALSE, 0);
    
    // Delay anzeigen (klein darunter)
    if(dep->delay != 0) {
        char delay_str[20];
        snprintf(delay_str, sizeof(delay_str), "%+d", dep->delay);
        
        GtkWidget *delay_label = gtk_label_new(delay_str);
        gtk_label_set_xalign(GTK_LABEL(delay_label), 1);
        gtk_widget_set_opacity(delay_label, 0.7);
        
        PangoAttrList *delay_attrs = pango_attr_list_new();
        pango_attr_list_insert(delay_attrs, pango_attr_scale_new(0.8));
        gtk_label_set_attributes(GTK_LABEL(delay_label), delay_attrs);
        pango_attr_list_unref(delay_attrs);
        
        gtk_box_pack_start(GTK_BOX(time_vbox), delay_label, FALSE, FALSE, 0);
    }
    
    gtk_box_pack_start(GTK_BOX(box), time_vbox, FALSE, FALSE, 0);
    
    return box;
}


// ============================================================================
// UI - STATION WIDGET
// ============================================================================

GtkWidget* create_station_widget(Station *station) {
    GtkWidget *frame = gtk_frame_new(NULL);
    gtk_widget_set_margin_start(frame, 10);
    gtk_widget_set_margin_end(frame, 10);
    gtk_widget_set_margin_top(frame, 10);
    gtk_widget_set_margin_bottom(frame, 10);
    
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_container_add(GTK_CONTAINER(frame), vbox);
    
    // Header mit Icon und Name
    GtkWidget *header_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(header_box, 15);
    gtk_widget_set_margin_top(header_box, 12);
    gtk_widget_set_margin_bottom(header_box, 5);
    
    // Station Icon
    GtkWidget *icon_label = gtk_label_new(NULL);
    PangoAttrList *icon_attrs = pango_attr_list_new();
    pango_attr_list_insert(icon_attrs, pango_attr_scale_new(1.5));
    gtk_label_set_attributes(GTK_LABEL(icon_label), icon_attrs);
    pango_attr_list_unref(icon_attrs);
    gtk_box_pack_start(GTK_BOX(header_box), icon_label, FALSE, FALSE, 0);


    
    // Station Name
    GtkWidget *name_label = gtk_label_new(station->name);
    gtk_label_set_xalign(GTK_LABEL(name_label), 0);
    PangoAttrList *name_attrs = pango_attr_list_new();
    pango_attr_list_insert(name_attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    pango_attr_list_insert(name_attrs, pango_attr_scale_new(1.4));
    gtk_label_set_attributes(GTK_LABEL(name_label), name_attrs);
    pango_attr_list_unref(name_attrs);
    gtk_box_pack_start(GTK_BOX(header_box), name_label, FALSE, FALSE, 0);
    
    // Walking time
    if(station->walking_time > 0) {
        char walk_str[50];
        snprintf(walk_str, sizeof(walk_str), "Fußweg %d min", station->walking_time);
        GtkWidget *walk_label = gtk_label_new(walk_str);
        gtk_widget_set_opacity(walk_label, 0.7);
        gtk_box_pack_start(GTK_BOX(header_box), walk_label, FALSE, FALSE, 0);
    }
    
    gtk_box_pack_start(GTK_BOX(vbox), header_box, FALSE, FALSE, 0);
    
    // Separator
    gtk_box_pack_start(GTK_BOX(vbox), 
                      gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 
                      FALSE, FALSE, 5);
    
    // Störungen anzeigen
    if(station->disruption_count > 0) {
        for(int i = 0; i < station->disruption_count; i++) {
            GtkWidget *disrupt_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_set_margin_start(disrupt_box, 15);
            gtk_widget_set_margin_end(disrupt_box, 15);
            gtk_widget_set_margin_top(disrupt_box, 5);
            gtk_widget_set_margin_bottom(disrupt_box, 5);
            
            GtkWidget *warn_label = gtk_label_new("⚠️");
            gtk_box_pack_start(GTK_BOX(disrupt_box), warn_label, FALSE, FALSE, 0);
            
            GtkWidget *disrupt_label = gtk_label_new(station->disruptions[i].summary);
            gtk_label_set_line_wrap(GTK_LABEL(disrupt_label), TRUE);
            gtk_label_set_xalign(GTK_LABEL(disrupt_label), 0);
            gtk_widget_set_opacity(disrupt_label, 0.8);
            gtk_box_pack_start(GTK_BOX(disrupt_box), disrupt_label, TRUE, TRUE, 0);
            
            gtk_box_pack_start(GTK_BOX(vbox), disrupt_box, FALSE, FALSE, 0);
        }
        
        gtk_box_pack_start(GTK_BOX(vbox), 
                          gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 
                          FALSE, FALSE, 3);
    }
    
    // Abfahrten
    if(station->departure_count > 0) {
        for(int i = 0; i < station->departure_count; i++) {
            GtkWidget *dep_row = create_departure_row(&station->departures[i], 
                                                       station->walking_time);
            gtk_box_pack_start(GTK_BOX(vbox), dep_row, FALSE, FALSE, 0);
        }
    } else {
        GtkWidget *no_dep = gtk_label_new("Keine Abfahrten in den nächsten 30 Minuten");
        gtk_widget_set_margin_top(no_dep, 10);
        gtk_widget_set_margin_bottom(no_dep, 10);
        gtk_widget_set_opacity(no_dep, 0.6);
        gtk_box_pack_start(GTK_BOX(vbox), no_dep, FALSE, FALSE, 0);
    }
    
    return frame;
}

// ============================================================================
// UI - LEGENDE
// ============================================================================

GtkWidget* create_legend() {
    GtkWidget *legend_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 20);
    gtk_widget_set_margin_start(legend_box, 15);
    gtk_widget_set_margin_end(legend_box, 15);
    gtk_widget_set_margin_top(legend_box, 10);
    gtk_widget_set_margin_bottom(legend_box, 10);

    // Linke Legende
    GtkWidget *legend_label = gtk_label_new(
        "🟢 > Fußweg    🟡 = Fußweg    🔴 < Fußweg    🟡 Störung"
    );
    gtk_label_set_xalign(GTK_LABEL(legend_label), 0.0); // linksbündig
    gtk_widget_set_opacity(legend_label, 0.7);

    // Rechter Infotext
    GtkWidget *info_label = gtk_label_new("Zeiten inkl. Delays (+/-)");
    gtk_label_set_xalign(GTK_LABEL(info_label), 1.0); // rechtsbündig
    gtk_widget_set_opacity(info_label, 0.7);

    // Spacer
    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);

    gtk_box_pack_start(GTK_BOX(legend_box), legend_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(legend_box), spacer, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(legend_box), info_label, FALSE, FALSE, 0);

    return legend_box;
}



// ============================================================================
// UI - UPDATE DISPLAY
// ============================================================================

void update_display(MonitorApp *app) {
    // Alte Widgets entfernen
    GList *children = gtk_container_get_children(GTK_CONTAINER(app->main_box));
    for(GList *iter = children; iter != NULL; iter = g_list_next(iter)) {
        gtk_widget_destroy(GTK_WIDGET(iter->data));
    }
    g_list_free(children);
    
    // Header mit Status und Uhrzeit
    GtkWidget *header_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(header_box, 15);
    gtk_widget_set_margin_end(header_box, 15);
    gtk_widget_set_margin_top(header_box, 12);
    gtk_widget_set_margin_bottom(header_box, 8);
    
    // Titel
    GtkWidget *title = gtk_label_new("BVG Abfahrten");
    PangoAttrList *title_attrs = pango_attr_list_new();
    pango_attr_list_insert(title_attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    pango_attr_list_insert(title_attrs, pango_attr_scale_new(1.6));
    gtk_label_set_attributes(GTK_LABEL(title), title_attrs);
    pango_attr_list_unref(title_attrs);
    gtk_box_pack_start(GTK_BOX(header_box), title, FALSE, FALSE, 0);
    
    // Spacer
    GtkWidget *spacer = gtk_label_new("");
    gtk_widget_set_hexpand(spacer, TRUE);
    gtk_box_pack_start(GTK_BOX(header_box), spacer, TRUE, TRUE, 0);
    

    // Status - WiFi Icon (animiert wenn live, statisch wenn offline)
    GtkWidget *status_image;
    
    if(app->is_live) {
        const char *icon_path = "assets/Wifi32.gif";
        
        GError *error = NULL;
        GdkPixbufAnimation *animation = gdk_pixbuf_animation_new_from_file(icon_path, &error);
        
        if(error) {
            log_error("Failed to load GIF: %s", error->message);
            g_error_free(error);
            status_image = gtk_label_new("🟢");
        } else if(!animation) {
            log_error("Animation is NULL");
            status_image = gtk_label_new("🟢");
        } else {
            gboolean is_static = gdk_pixbuf_animation_is_static_image(animation);
            //log_info("Animation loaded. Is static: %s", is_static ? "YES" : "NO");
            
            if(is_static) {
                // GIF ist statisch - nur ein Frame
                //log_error("GIF is static, not animated!");
                GdkPixbuf *pixbuf = gdk_pixbuf_animation_get_static_image(animation);
                status_image = gtk_image_new_from_pixbuf(pixbuf);
                // pixbuf nicht unref - gehört zur Animation
            } else {
                // Animiertes GIF
                //log_info("Creating animated image from GIF");
                status_image = gtk_image_new_from_animation(animation);
                int icon_size = 20;
                gtk_widget_set_size_request(status_image, icon_size, icon_size);
            }
            
            g_object_unref(animation);
        }
    } else {
        // Offline: statisches Bild
        const char *icon_path = "assets/Wifi_offline.png";
        
        GError *error = NULL;
        GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(icon_path, 32, 32, TRUE, &error);
        
        if(pixbuf) {
            status_image = gtk_image_new_from_pixbuf(pixbuf);
            g_object_unref(pixbuf);
            gtk_widget_set_opacity(status_image, 0.3);
        } else {
            log_error("Could not load offline icon: %s", error ? error->message : "unknown error");
            if(error) g_error_free(error);
            status_image = gtk_label_new("🔴");
        }
    }

    app->status_icon_widget = status_image;
    gtk_box_pack_start(GTK_BOX(header_box), status_image, FALSE, FALSE, 0);

    
    // Uhrzeit
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[20];
    strftime(time_str, sizeof(time_str), "%H:%M:%S", tm_info);
    app->time_label = gtk_label_new(time_str);
    PangoAttrList *time_attrs = pango_attr_list_new();
    pango_attr_list_insert(time_attrs, pango_attr_family_new("monospace"));
    gtk_label_set_attributes(GTK_LABEL(app->time_label), time_attrs);
    pango_attr_list_unref(time_attrs);
    gtk_box_pack_start(GTK_BOX(header_box), app->time_label, FALSE, FALSE, 0);
    
    gtk_box_pack_start(GTK_BOX(app->main_box), header_box, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(app->main_box), 
                      gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 
                      FALSE, FALSE, 0);
    
    // Stationen anzeigen
    // for(int i = 0; i < app->config->station_count; i++) {
    //     GtkWidget *station_widget = create_station_widget(&app->config->stations[i]);
    //     gtk_box_pack_start(GTK_BOX(app->main_box), station_widget, FALSE, FALSE, 0);
    // }
    GtkWidget *stations_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(stations_hbox, 10);
    gtk_widget_set_margin_end(stations_hbox, 10);

    for(int i = 0; i < app->config->station_count; i++) {
        GtkWidget *station_widget = create_station_widget(&app->config->stations[i]);
        gtk_widget_set_hexpand(station_widget, TRUE);
        gtk_box_pack_start(GTK_BOX(stations_hbox), station_widget, TRUE, TRUE, 0);
    }

    gtk_box_pack_start(GTK_BOX(app->main_box), stations_hbox, TRUE, TRUE, 0);

    //gtk_box_pack_start(GTK_BOX(app->main_box), stations_hbox, TRUE, TRUE, 0);
    
    // Separator vor Legende
    gtk_box_pack_start(GTK_BOX(app->main_box), 
                      gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 
                      FALSE, FALSE, 0);
    
    // Legende am unteren Rand
    GtkWidget *legend = create_legend();
    gtk_box_pack_end(GTK_BOX(app->main_box), legend, FALSE, FALSE, 0);
    
    gtk_widget_show_all(app->window);

    
    gtk_widget_show_all(app->window);
}

// ============================================================================
// TIMER CALLBACKS
// ============================================================================

gboolean update_clock(gpointer data) {
    MonitorApp *app = (MonitorApp *)data;
    
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char time_str[20];
    strftime(time_str, sizeof(time_str), "%H:%M:%S", tm_info);
    
    if(app->time_label) {
        gtk_label_set_text(GTK_LABEL(app->time_label), time_str);
    }
    
    // Status aktualisieren wenn zu alt
    if(now - app->last_update > MAX_OFFLINE_TIME) {
        app->is_live = FALSE;
        if(app->status_label) {
            gtk_label_set_text(GTK_LABEL(app->status_label), "🔴 Offline");
        }
    }
    
    return G_SOURCE_CONTINUE;
}

gboolean refresh_data(gpointer data) {
    MonitorApp *app = (MonitorApp *)data;
    
    log_info("Fetching departure data...");
    
    gboolean success = TRUE;
    int total_departures = 0;
    
    for(int i = 0; i < app->config->station_count; i++) {
        Station *station = &app->config->stations[i];
        
        log_info("Fetching for %s (%s)", station->name, station->id);
        
        int count = bvg_get_departures(station->id, 
                                       station->departures, 
                                       MAX_DEPARTURES);
        
        if(count >= 0) {
            station->departure_count = count;
            total_departures += count;
            log_info("  -> %d departures", count);
        } else {
            success = FALSE;
            log_error("Failed to fetch for %s", station->name);
        }
    }
    
    if(success) {
        app->is_live = TRUE;
        app->last_update = time(NULL);
        log_info("Data updated successfully - %d total departures", total_departures);
    } else {
        app->is_live = FALSE;
        log_error("Failed to update data");
    }
    
    update_display(app);
    
    return G_SOURCE_CONTINUE;
}


// ============================================================================
// CLEANUP & MAIN
// ============================================================================

void cleanup(MonitorApp *app) {
    log_info("Cleaning up...");
    
    if(app->timer_id > 0) {
        g_source_remove(app->timer_id);
    }
    if(app->clock_timer_id > 0) {
        g_source_remove(app->clock_timer_id);
    }
    
    if(app->config) {
        free(app->config);
    }
}

int main(int argc, char *argv[]) {
    // Config-Pfad
    const char *config_path = argc > 1 ? argv[1] : "config/config_example.json";
    
    log_info("=== BVG Abfahrtsmonitor gestartet ===");
    log_info("Config: %s", config_path);
    
    // GTK & CURL initialisieren
    gtk_init(&argc, &argv);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);
    
    // Config laden
    Config *config = load_config(config_path);
    if(!config) {
        log_error("Failed to load config");
        return 1;
    }
    
    if(config->station_count == 0) {
        log_error("No stations configured");
        free(config);
        return 1;
    }
    
    // App initialisieren
    MonitorApp app = {0};
    app.config = config;
    app.is_live = FALSE;
    app.last_update = 0;
    
    // Hauptfenster
    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.window), "BVG Abfahrtsmonitor");
    gtk_window_set_default_size(GTK_WINDOW(app.window), config->width, config->height);
    
    if(config->fullscreen) {
        gtk_window_fullscreen(GTK_WINDOW(app.window));
    }
    
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    
    // Scrolled Window
    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    
    app.main_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(scrolled), app.main_box);
    gtk_container_add(GTK_CONTAINER(app.window), scrolled);
    
    // Erste Aktualisierung
    refresh_data(&app);
    
    // Timer starten
    app.timer_id = g_timeout_add_seconds(config->refresh_interval, refresh_data, &app);
    app.clock_timer_id = g_timeout_add_seconds(1, update_clock, &app);
    
    log_info("Timers started - refresh every %d seconds", config->refresh_interval);

    


    
    gtk_widget_show_all(app.window);
    
    log_info("Entering main loop");
    gtk_main();
    
    cleanup(&app);
    curl_global_cleanup();
    
    log_info("=== BVG Abfahrtsmonitor beendet ===");
    
    return 0;
}