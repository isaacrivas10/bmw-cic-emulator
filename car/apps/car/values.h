/* values.h -- what the Car app can show, one line per value.  How each engine computer is asked for it: engines.h (made from BMW's own tables).
 * key (car.conf, CSV), name, unit, shown range, decimals, from here on orange (0: never), group.  An engine that has no such value: not on the lists.
 * On the F13 650i (MSD85, 0F1090), 2026-12-23, engine idling: the first eight, rpm, alternator load and temperature gave plausible numbers.  Battery: 460A is
 * always 0 there, 586A (battery sensor) said 14.0 V.  The others, and every value of another engine: UNTESTED on a car */
#ifndef CAR_VALUES_H
#define CAR_VALUES_H
typedef struct { const char *key, *name, *unit; double lo, hi; int dec; double warn; int group; } Value;
enum { RPM = 4 };                                /* the line of the engine speed */
static const char *const GROUP[] = { "Engine", "Temperatures", "Air and boost", "Fuel", "Electrical", "Driving" };
static const Value BASE[] = {                    /* as shown: V, units.h */
    { "boost", "Boost", "bar", -1, 1.2, 2, 1.0, 2 },
    { "oil", "Oil", "\177C", 0, 160, 0, 130, 1 },
    { "coolant", "Coolant", "\177C", 0, 140, 0, 118, 1 },
    { "battery", "Battery", "V", 9, 16, 1, 15.5, 4 },
    { "rpm", "Engine speed", "rpm", 0, 7000, 0, 6500, 0 },
    { "intake", "Intake air", "\177C", 0, 100, 0, 70, 1 },
    { "load", "Load", "%", 0, 100, 0, 0, 0 },
    { "fuel", "Fuel in tank", "l", 0, 70, 0, 0, 3 },
    { "speed", "Speed", "km/h", 0, 250, 0, 0, 5 },
    { "pedal", "Accelerator", "%", 0, 100, 0, 0, 5 },
    { "brake", "Brake pressure", "bar", 0, 120, 0, 0, 5 },
    { "torque", "Torque", "Nm", 0, 700, 0, 0, 0 },
    { "ignition", "Ignition cyl. 1", "\177", -20, 50, 0, 0, 0 },
    { "lambda1", "Lambda bank 1", "", 0.6, 1.4, 2, 0, 0 },
    { "lambda2", "Lambda bank 2", "", 0.6, 1.4, 2, 0, 0 },
    { "radiator", "Radiator outlet", "\177C", 0, 140, 0, 0, 1 },
    { "outside", "Outside", "\177C", -20, 50, 0, 0, 1 },
    { "charge1", "Charge air bank 1", "\177C", 0, 100, 0, 70, 1 },
    { "charge2", "Charge air bank 2", "\177C", 0, 100, 0, 70, 1 },
    { "exhaust1", "Exhaust bank 1", "\177C", 0, 1000, 0, 0, 1 },
    { "exhaust2", "Exhaust bank 2", "\177C", 0, 1000, 0, 0, 1 },
    { "ecu", "Engine computer", "\177C", 0, 100, 0, 0, 1 },
    { "manifold", "Manifold", "hPa", 0, 2200, 0, 0, 2 },
    { "ambient", "Outside air", "hPa", 700, 1100, 0, 0, 2 },
    { "turbo1", "Turbo bank 1", "hPa", 0, 2200, 0, 0, 2 },
    { "turbo2", "Turbo bank 2", "hPa", 0, 2200, 0, 0, 2 },
    { "waste1", "Wastegate 1", "%", 0, 100, 0, 0, 2 },
    { "waste2", "Wastegate 2", "%", 0, 100, 0, 0, 2 },
    { "air1", "Air mass bank 1", "kg/h", 0, 1000, 0, 0, 2 },
    { "air2", "Air mass bank 2", "kg/h", 0, 1000, 0, 0, 2 },
    { "rail1", "Rail bank 1", "bar", 0, 220, 0, 0, 3 },
    { "rail2", "Rail bank 2", "bar", 0, 220, 0, 0, 3 },
    { "flow", "Fuel demand", "l/h", 0, 200, 0, 0, 3 },
    { "altload", "Alternator load", "%", 0, 100, 0, 0, 4 },
    { "alttemp", "Alternator", "\177C", 0, 150, 0, 0, 4 },
    { "power", "Power", "PS", 0, 500, 0, 0, 0 },
    { "gear", "Gear", "", 0, 6, 0, 0, 5 }, /* "berechneter Gang", from the engine: also with a manual gearbox.  UNTESTED: 0 = neutral?  Reverse? */
    /* diesels */
    { "charge", "Charge air", "\177C", 0, 100, 0, 70, 1 },
    { "target", "Boost target", "bar", -0.5, 2.5, 2, 0, 2 },
    { "air", "Air mass", "kg/h", 0, 1200, 0, 0, 2 },
    { "rail", "Rail pressure", "bar", 0, 2000, 0, 0, 3 },
    { "fueltemp", "Fuel", "\177C", 0, 120, 0, 0, 1 },
    { "inject", "Injected", "mg", 0, 100, 1, 0, 3 },
    { "exhaust", "Exhaust, filter", "\177C", 0, 1000, 0, 0, 1 },
    { "catalyst", "Exhaust, catalyst", "\177C", 0, 1000, 0, 0, 1 },
    { "soot", "Soot in the filter", "g", 0, 60, 1, 0, 0 },
    { "filter", "Filter resistance", "hPa", 0, 500, 0, 0, 0 },
    /* from the battery sensor (IBS) */
    { "soc", "Battery charge", "%", 0, 100, 0, 0, 4 },
    { "batcur", "Battery current", "A", -100, 100, 1, 0, 4 },
    { "battemp", "Battery temp.", "\177C", -20, 80, 0, 0, 4 },
    { "health", "Battery health", "%", -50, 50, 0, 0, 4 },       /* BMW's number has a sign: not "100 % is new" */
};
#define NV ((int)(sizeof BASE / sizeof BASE[0]))
#define ON_MAX 16                                /* two temporary lists of eight */
#endif
