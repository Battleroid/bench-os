// The app suite: registers the desk accessories and small apps, one file each.
#include "t5desk/app.h"

void app_calc_register(void);
void app_sticky_register(void);
void app_clock_register(void);
void app_calendar_register(void);
void app_puzzle_register(void);
void app_keyview_register(void);
void app_picture_register(void);
void app_find_register(void);
void app_graph_register(void);
void app_thermal_register(void);
void app_air_register(void);
void app_motion_register(void);
void app_meter_register(void);
void app_web_register(void);
void app_cardsetup_register(void);

void app_suite_register(void)
{
    app_calc_register();
    app_sticky_register();
    app_clock_register();
    app_calendar_register();
    app_puzzle_register();
    app_keyview_register();
    app_picture_register();
    app_find_register();
    app_graph_register();
    app_thermal_register();
    app_air_register();
    app_motion_register();
    app_meter_register();
    app_web_register();
    app_cardsetup_register();
}
