/*
 * BVG Config Maker
 * Interaktives Tool zum Erstellen einer config.json für den BVG Monitor
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>
#include <json-c/json.h>

#define MAX_STATIONS 6
#define MAX_SEARCH_RESULTS 10
#define INPUT_WIDTH 256

typedef struct {
    char *data;
    size_t size;
} MemoryStruct;

typedef struct {
    char id[50];
    char name[200];
    char type[50];
} SearchResult;

typedef struct {
    char id[50];
    char name[200];
    int walking_time;
} StationConfig;

// CURL Callback
static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t realsize = size * nmemb;
    MemoryStruct *mem = (MemoryStruct *)userp;
    
    char *ptr = realloc(mem->data, mem->size + realsize + 1);
    if(!ptr) {
        fprintf(stderr, "ERROR: realloc failed\n");
        return 0;
    }
    
    mem->data = ptr;
    memcpy(&(mem->data[mem->size]), contents, realsize);
    mem->size += realsize;
    mem->data[mem->size] = 0;
    
    return realsize;
}

// Stationen suchen
int search_stations(const char *query, SearchResult *results, int max_results) {
    CURL *curl;
    CURLcode res;
    MemoryStruct chunk = {0};
    char url[512];
    int count = 0;
    
    // URL encode query
    curl = curl_easy_init();
    if(!curl) {
        fprintf(stderr, "ERROR: curl_easy_init failed\n");
        return 0;
    }
    
    char *encoded_query = curl_easy_escape(curl, query, 0);
    snprintf(url, sizeof(url), 
             "https://v6.bvg.transport.rest/locations?query=%s&results=%d", 
             encoded_query, max_results);
    curl_free(encoded_query);
    
    printf("Suche nach '%s'...\n", query);
    
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "BVG-Config-Maker/1.0");
    
    res = curl_easy_perform(curl);
    
    if(res != CURLE_OK) {
        fprintf(stderr, "ERROR: curl_easy_perform failed: %s\n", curl_easy_strerror(res));
        curl_easy_cleanup(curl);
        free(chunk.data);
        return 0;
    }
    
    // JSON parsen
    struct json_object *root = json_tokener_parse(chunk.data);
    if(!root) {
        fprintf(stderr, "ERROR: json_tokener_parse failed\n");
        curl_easy_cleanup(curl);
        free(chunk.data);
        return 0;
    }
    
    if(json_object_get_type(root) == json_type_array) {
        int len = json_object_array_length(root);
        
        for(int i = 0; i < len && count < max_results; i++) {
            struct json_object *item = json_object_array_get_idx(root, i);
            struct json_object *type_obj, *id_obj, *name_obj;
            
            if(json_object_object_get_ex(item, "type", &type_obj)) {
                const char *type = json_object_get_string(type_obj);
                
                // Nur Stops und Stations
                if(strcmp(type, "stop") == 0 || strcmp(type, "station") == 0) {
                    if(json_object_object_get_ex(item, "id", &id_obj) &&
                       json_object_object_get_ex(item, "name", &name_obj)) {
                        
                        strncpy(results[count].id, json_object_get_string(id_obj), 49);
                        results[count].id[49] = '\0';
                        
                        strncpy(results[count].name, json_object_get_string(name_obj), 199);
                        results[count].name[199] = '\0';
                        
                        strncpy(results[count].type, type, 49);
                        results[count].type[49] = '\0';
                        
                        count++;
                    }
                }
            }
        }
    }
    
    json_object_put(root);
    curl_easy_cleanup(curl);
    free(chunk.data);
    
    return count;
}

// Eingabe von Benutzer lesen
void read_input(char *buffer, size_t size) {
    if(fgets(buffer, size, stdin)) {
        // Newline entfernen
        size_t len = strlen(buffer);
        if(len > 0 && buffer[len-1] == '\n') {
            buffer[len-1] = '\0';
        }
    }
}

// Ja/Nein Frage
int ask_yes_no(const char *question) {
    char answer[10];
    printf("%s (j/n): ", question);
    read_input(answer, sizeof(answer));
    return (answer[0] == 'j' || answer[0] == 'J' || answer[0] == 'y' || answer[0] == 'Y');
}

// Integer eingeben
int read_int(const char *prompt, int min, int max, int default_val) {
    char buffer[50];
    printf("%s [%d-%d, Standard: %d]: ", prompt, min, max, default_val);
    read_input(buffer, sizeof(buffer));
    
    if(strlen(buffer) == 0) {
        return default_val;
    }
    
    int val = atoi(buffer);
    if(val < min) val = min;
    if(val > max) val = max;
    
    return val;
}

// Station hinzufügen
int add_station(StationConfig *stations, int current_count, int max_count) {
    if(current_count >= max_count) {
        printf("\n❌ Maximale Anzahl Stationen (%d) erreicht.\n", max_count);
        return current_count;
    }
    
    char query[INPUT_WIDTH];
    printf("\n📍 Station hinzufügen\n");
    printf("===================\n");
    printf("Suchbegriff (Name oder Adresse): ");
    read_input(query, sizeof(query));
    
    if(strlen(query) == 0) {
        printf("Abgebrochen.\n");
        return current_count;
    }
    
    // Suche durchführen
    SearchResult results[MAX_SEARCH_RESULTS];
    int result_count = search_stations(query, results, MAX_SEARCH_RESULTS);
    
    if(result_count == 0) {
        printf("\n❌ Keine Stationen gefunden für '%s'\n", query);
        return current_count;
    }
    
    // Ergebnisse anzeigen
    printf("\n✅ %d Stationen gefunden:\n\n", result_count);
    for(int i = 0; i < result_count; i++) {
        printf("  [%d] %s\n", i+1, results[i].name);
        printf("      ID: %s\n", results[i].id);
        printf("\n");
    }
    
    // Auswahl
    int selection = read_int("Welche Station", 1, result_count, 1);
    selection--; // 0-basiert
    
    // Gehzeit abfragen
    int walking_time = read_int("Gehzeit in Minuten", 0, 30, 0);
    
    // Station speichern
    StationConfig *station = &stations[current_count];
    strncpy(station->id, results[selection].id, 49);
    station->id[49] = '\0';
    strncpy(station->name, results[selection].name, 199);
    station->name[199] = '\0';
    station->walking_time = walking_time;
    
    printf("\n✅ Station hinzugefügt: %s", station->name);
    if(walking_time > 0) {
        printf(" (🚶 %d min)", walking_time);
    }
    printf("\n");
    
    return current_count + 1;
}

// Config speichern
int save_config(const char *filename, StationConfig *stations, int station_count,
                int width, int height, int fullscreen, int refresh_interval) {
    
    // JSON Objekt erstellen
    struct json_object *root = json_object_new_object();
    
    // Display-Einstellungen
    json_object_object_add(root, "displayWidth", json_object_new_int(width));
    json_object_object_add(root, "displayHeight", json_object_new_int(height));
    json_object_object_add(root, "fullscreen", json_object_new_boolean(fullscreen));
    json_object_object_add(root, "refreshInterval", json_object_new_int(refresh_interval));
    
    // Stationen Array
    struct json_object *stations_array = json_object_new_array();
    
    for(int i = 0; i < station_count; i++) {
        struct json_object *station = json_object_new_object();
        json_object_object_add(station, "id", json_object_new_string(stations[i].id));
        json_object_object_add(station, "name", json_object_new_string(stations[i].name));
        json_object_object_add(station, "walkingTime", json_object_new_int(stations[i].walking_time));
        
        json_object_array_add(stations_array, station);
    }
    
    json_object_object_add(root, "stations", stations_array);
    
    // In Datei schreiben
    const char *json_str = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PRETTY);
    
    FILE *fp = fopen(filename, "w");
    if(!fp) {
        fprintf(stderr, "ERROR: Konnte Datei nicht öffnen: %s\n", filename);
        json_object_put(root);
        return 0;
    }
    
    fprintf(fp, "%s\n", json_str);
    fclose(fp);
    
    json_object_put(root);
    
    return 1;
}

// Config anzeigen
void show_config(StationConfig *stations, int station_count) {
    printf("\n📋 Aktuelle Konfiguration:\n");
    printf("==========================\n\n");
    
    if(station_count == 0) {
        printf("  Keine Stationen konfiguriert\n");
    } else {
        for(int i = 0; i < station_count; i++) {
            printf("  %d. %s", i+1, stations[i].name);
            if(stations[i].walking_time > 0) {
                printf(" (🚶 %d min)", stations[i].walking_time);
            }
            printf("\n");
            printf("     ID: %s\n", stations[i].id);
            printf("\n");
        }
    }
}

int main(int argc, char *argv[]) {
    printf("\n");
    printf("╔═══════════════════════════════════════╗\n");
    printf("║   🚇 BVG Config Maker                ║\n");
    printf("║   Erstelle config.json für Monitor   ║\n");
    printf("╚═══════════════════════════════════════╝\n");
    printf("\n");
    
    curl_global_init(CURL_GLOBAL_DEFAULT);
    
    StationConfig stations[MAX_STATIONS];
    int station_count = 0;
    
    // Display-Einstellungen
    printf("📺 Display-Einstellungen\n");
    printf("========================\n");
    
    int width = read_int("Breite in Pixel", 320, 3840, 800);
    int height = read_int("Höhe in Pixel", 240, 2160, 480);
    int fullscreen = ask_yes_no("Fullscreen aktivieren?");
    int refresh_interval = read_int("Aktualisierungsinterval (Sekunden)", 5, 300, 15);
    
    printf("\n✅ Display: %dx%d, %s, alle %ds aktualisieren\n", 
           width, height, fullscreen ? "Fullscreen" : "Fenster", refresh_interval);
    
    // Stationen hinzufügen
    printf("\n📍 Stationen konfigurieren\n");
    printf("==========================\n");
    
    while(station_count < MAX_STATIONS) {
        station_count = add_station(stations, station_count, MAX_STATIONS);
        
        if(station_count > 0 && station_count < MAX_STATIONS) {
            if(!ask_yes_no("\nWeitere Station hinzufügen?")) {
                break;
            }
        }
    }
    
    if(station_count == 0) {
        printf("\n❌ Keine Stationen konfiguriert. Abbruch.\n");
        curl_global_cleanup();
        return 1;
    }
    
    // Zusammenfassung
    show_config(stations, station_count);
    
    // Speichern
    printf("\n💾 Speichern\n");
    printf("============\n");
    
    char filename[INPUT_WIDTH];
    printf("Dateiname [Standard: config.json]: ");
    read_input(filename, sizeof(filename));
    
    if(strlen(filename) == 0) {
        strcpy(filename, "config.json");
    }
    
    if(save_config(filename, stations, station_count, width, height, fullscreen, refresh_interval)) {
        printf("\n✅ Konfiguration gespeichert: %s\n", filename);
        printf("\nStarte den Monitor mit:\n");
        printf("  ./bvg_monitor %s\n\n", filename);
    } else {
        printf("\n❌ Fehler beim Speichern der Konfiguration\n");
        curl_global_cleanup();
        return 1;
    }
    
    curl_global_cleanup();
    return 0;
}