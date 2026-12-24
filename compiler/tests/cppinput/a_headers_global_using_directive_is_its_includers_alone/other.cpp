// a file that reads neither library's header, with global functions of names vg and fmtlib declare
double scale(double value) { return value / 2.0; }
double width(double value) { return value; }

double halved() { return scale(3); }
double widened() { return width(2); }
