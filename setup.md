# Pudding_BVG

## Intro

This tool is for displaying the departures of the berlin public transport.
It uses the publicly available [BVG Rest API](v6.bvg.transport.rest) to show important stats.  

The intended environment is a raspberry pi with some sort of small connected display.

## Setup
- inside of **Ubuntu** clone the repository.
- run the binary **config_maker.exe** in the ```/build``` directory and follow instructions.
- open the other binary **bvg_monitor.exe** with the new config as a parameter in terminal.
See:
    ```
    ./bvg_monitor.exe config_example.json
    ```

## Compilation

- install all required packages for gtk, curl and json.
- run ```make all``` to compile the monitor.c
- to compile the config_maker.c run ``` make maker```
