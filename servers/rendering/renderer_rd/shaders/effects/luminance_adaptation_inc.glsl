highp float luminance_adapt(highp float l, highp float strength, highp float pivot) {
	if (strength >= 1.0 || !(l > 0.0) || l >= pivot) {
		return l;
	}
	return pivot * exp2(log2(l / pivot) * max(strength, 0.05));
}

highp float luminance_unadapt(highp float l, highp float strength, highp float pivot) {
	if (strength >= 1.0 || !(l > 0.0) || l >= pivot) {
		return l;
	}
	return pivot * exp2(log2(l / pivot) / max(strength, 0.05));
}
