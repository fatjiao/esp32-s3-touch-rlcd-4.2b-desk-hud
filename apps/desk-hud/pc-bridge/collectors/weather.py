# 从天气服务读取城市实况及日温度范围，成功结果缓存十分钟，失败时保留旧值或初始占位值。
from urllib.parse import urlencode

from .remote import RemoteCache, fetch_json, number


# 为指定城市建立后台刷新缓存，保留城市标识以便缺少天气数据时展示。
def weather_cache(city, city_zh):
    # 深圳直接使用内置坐标，其他城市在首次刷新时解析。
    location = (22.5455, 114.0683) if city.lower() == "shenzhen" else None
    base = dict(city=city, city_zh=city_zh)

    def fetch():
        nonlocal location
        # 地理编码成功后将首个结果留在闭包中，后续天气刷新复用坐标。
        if location is None:
            query = urlencode({"name": city, "count": 1, "language": "en"})
            result = fetch_json("https://geocoding-api.open-meteo.com/v1/search?" + query)["results"][0]
            location = result["latitude"], result["longitude"]
        query = urlencode({
            "latitude": location[0], "longitude": location[1], "timezone": "auto",
            "current": "temperature_2m,relative_humidity_2m,weather_code",
            "daily": "temperature_2m_min,temperature_2m_max", "forecast_days": 1,
        })
        data = fetch_json("https://api.open-meteo.com/v1/forecast?" + query)
        # 按服务端当地时区取当日高低温，实况字段提供当前温湿度和天气码。
        current, daily = data["current"], data["daily"]
        code = int(number(current["weather_code"], 0, 99, 0))
        # 将服务端数字码折叠为 HUD 的简短分类，使用同一组字段发布整条结果。
        if code == 0:
            condition = "Clear"
        elif code <= 3:
            condition = "Cloudy"
        elif code <= 48:
            condition = "Fog"
        elif 71 <= code <= 77 or code in (85, 86):
            condition = "Snow"
        else:
            condition = "Storm" if code >= 95 else "Rain"
        return dict(base, source="open-meteo", condition=condition,
                    temp_c=number(current["temperature_2m"], -100, 100, 1),
                    humidity_pct=number(current["relative_humidity_2m"], 0, 100, 1),
                    low_c=number(daily["temperature_2m_min"][0], -100, 100, 1),
                    high_c=number(daily["temperature_2m_max"][0], -100, 100, 1))

    # 首次读取返回城市和未知指标；过期后后台刷新，失败保留旧天气并标记 stale。
    return RemoteCache(dict(base, condition="Unavailable", temp_c=None,
                            humidity_pct=None, low_c=None, high_c=None), fetch, 600)
