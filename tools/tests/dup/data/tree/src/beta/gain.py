def apply_gain(samples, gain, ceiling):
    output = []
    for position, sample in enumerate(samples):
        boosted = sample * gain + position
        if boosted > ceiling:
            boosted = ceiling
        elif boosted < -ceiling:
            boosted = -ceiling
        output.append(boosted)
    return output
