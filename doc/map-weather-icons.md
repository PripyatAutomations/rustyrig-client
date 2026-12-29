# Optional METAR weather condition icons

The map Layers panel includes **Weather condition icons (METAR)**, an
independent, initially disabled layer. It shares the existing Aviation
Weather Center METAR cache and refresh worker; there is **no second HTTP
request** for pictograms. This layer and the station-model/METAR layer
can be enabled separately and each has its own opacity and saved z-order.

## Interpretation

The headless METAR parser reads `wxString` (significant weather), `cover`
or the first `clouds[0].cover` entry, and `obsTime` (Unix UTC seconds).
Weather-code priority is thunderstorms, frozen precipitation, liquid
precipitation, fog/mist/haze, then cloud cover. When none of these
fields reports a recognized condition, no icon is shown. Weather
observations are **not forecasts**; codes are not inferred from
temperature, daylight, cloud imagery or regional weather gradients.

GTK draws small, vector-based icons for clear, partly cloudy,
cloudy/overcast, rain, snow, thunderstorms and fog/mist/haze. Icons use
GTK logical dimensions rather than physical pixel sizes, so
HiDPI/fractional scaling remains GTK's responsibility.

## Decluttering

A fixed spatial acceptance radius suppresses crowded nearby stations
before painting. At worldwide view the cap is 24 icons, rising to
42/80/140 as the operator zooms in. Icons outside the map viewport,
without a recognizable condition, or with known observations older than
three hours are suppressed. An entire cached snapshot older than
three hours is also hidden. No stale-weather pictogram is fabricated.

Hover identifies station and condition. Right-click displays station
ID, significant weather code, optional air temperature and the
observation's UTC time.

## Source and availability

Data: [Aviation Weather Center METAR API](https://aviationweather.gov/data/api/).
The same selected global airport sample already used by the METAR
station-model and land-temperature layers supplies the conditions.
The icon layer is not complete global coverage and does not model
weather away from reporting stations. Its code path is native C/GTK
and Cairo; it introduces no Node.js or external icon dependency.
