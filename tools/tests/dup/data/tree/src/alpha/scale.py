def scale_readings(readings, factor, limit):
    result = []
    for index, value in enumerate(readings):
        adjusted = value * factor + index
        if adjusted > limit:
            adjusted = limit
        elif adjusted < -limit:
            adjusted = -limit
        result.append(adjusted)
    return result
