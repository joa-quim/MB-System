/*--------------------------------------------------------------------
 *    The MB-system:  mbgrid.c  5/2/94
 *
 *    Copyright (c) 1993-2025 by
 *    David W. Caress (caress@mbari.org)
 *      Monterey Bay Aquarium Research Institute
 *      Moss Landing, California, USA
 *    Dale N. Chayes
 *      Center for Coastal and Ocean Mapping
 *      University of New Hampshire
 *      Durham, New Hampshire, USA
 *    Christian dos Santos Ferreira
 *      MARUM
 *      University of Bremen
 *      Bremen Germany
 *
 *    MB-System was created by Caress and Chayes in 1992 at the
 *      Lamont-Doherty Earth Observatory
 *      Columbia University
 *      Palisades, NY 10964
 *
 *    See README.md file for copying and redistribution conditions.
 *--------------------------------------------------------------------*/
/*
 * mbgrid is a utility used to grid bathymetry, amplitude, or
 * sidescan data contained in a set of swath sonar data files.
 * This program uses one of four algorithms (gaussian weighted mean,
 * median filter, minimum filter, maximum filter) to grid regions
 * covered by swaths and then fills in gaps between
 * the swaths (to the degree specified by the user) using a minimum
 * curvature algorithm.
 *
 * The April 1995 version reinstated the use of the IGPP/SIO zgrid routine
 * for thin plate spline interpolation. The zgrid code has been
 * translated from Fortran to C. The zgrid algorithm is much
 * faster than the Wessel and Smith minimum curvature algorithm
 * from the GMT program surface used in recent versions of mbgrid.
 *
 * The July 2002 version allows the creation of grids using
 * UTM eastings and northings rather than uniformly spaced
 * in longitude and latitude.
 *
 * Author:  D. W. Caress
 * Date:  February 22, 1993
 *
 * Algorithm -F9 is CUBE, the Combined Uncertainty and Bathymetric
 * Estimator of Calder & Mayer, CCOM/JHC, University of New Hampshire.
 * It runs through MB-System's CUBE engine in src/mbaux/mb_cube.c, as
 * the program does; the module keeps its own -F9 modifiers +o +m +u +v
 * and their defaults.
 *
 * GMT module port of utilities/mbgrid.cc — November 2026.
 */

#define THIS_MODULE_NAME    "mbgrid"
#define THIS_MODULE_LIB     "mbsystem"
#define THIS_MODULE_PURPOSE "grid bathymetry, amplitude, or sidescan data of a set of swath sonar data files"
/* -I is the input datalist; -O is the fileroot of the grids mbgrid writes itself (with its own
   grid writer, as the program), not a grid handed back through the API */
#define THIS_MODULE_KEYS    "ID{"
#define THIS_MODULE_NEEDS   ""
#define THIS_MODULE_OPTIONS "->V"

#include "gmt_dev.h"
#include "mb_gmt_compat.h"

#include <ctype.h>
#include <math.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

#include "mb_aux.h"
#include "mb_cube.h"
#include "mb_define.h"

#include "mb_format.h"
#include "mb_io.h"
#include "mb_status.h"
#include "mb_gmt_opts.h"

/* One shell word for system() or popen(): the text quoted, or the text itself
   if it cannot be quoted */
static const char *shell_word(const char *text, char *out, size_t size) {
	return mb_shell_quote(text, out, size) != NULL ? out : text;
}

/* gridding algorithms */
#define MBGRID_WEIGHTED_MEAN              1
#define MBGRID_MEDIAN_FILTER              2
#define MBGRID_MINIMUM_FILTER             3
#define MBGRID_MAXIMUM_FILTER             4
#define MBGRID_WEIGHTED_FOOTPRINT_SLOPE   5
#define MBGRID_WEIGHTED_FOOTPRINT         6
#define MBGRID_MINIMUM_WEIGHTED_MEAN      7
#define MBGRID_MAXIMUM_WEIGHTED_MEAN      8
#define MBGRID_CUBE                       9

/* grid format definitions */
#define MBGRID_ASCII    1
#define MBGRID_OLDGRD   2
#define MBGRID_CDFGRD   3
#define MBGRID_ARCASCII 4
#define MBGRID_GMTGRD   100

/* gridded data type */
#define MBGRID_DATA_BATHYMETRY 1
#define MBGRID_DATA_TOPOGRAPHY 2
#define MBGRID_DATA_AMPLITUDE  3
#define MBGRID_DATA_SIDESCAN   4

/* flag for no data in grid */
#define NO_DATA_FLAG 99999

/* number of data to be allocated at a time */
#define REALLOC_STEP_SIZE 25

/* most data points the spline interpolation takes: mb_zgrid() holds three
   floats per point in one array indexed with int */
#define MBGRID_ZGRID_POINTS_MAX ((INT_MAX - 3) / 3)

/* usage of footprint based weight */
#define MBGRID_USE_NO          0
#define MBGRID_USE_YES         1
#define MBGRID_USE_CONDITIONAL 2

/* interpolation mode */
#define MBGRID_INTERP_NONE 0
#define MBGRID_INTERP_GAP  1
#define MBGRID_INTERP_NEAR 2
#define MBGRID_INTERP_ALL  3

/* shift mode */
#define MBGRID_SHIFT_NONE   0
#define MBGRID_SHIFT_BOUNDS 1
#define MBGRID_SHIFT_DATA   2

/* comparison threshold */
#define MBGRID_TINY 0.00000001

/* maximum allowed beam grazing angle */
#define FOOT_THETA_MAX 85.0

/* interpolation algorithm: zgrid (default) vs surface */
/* #define USESURFACE */

/* program identifiers */
static const char help_message[] =
	"mbgrid is an utility used to grid bathymetry, amplitude, or\n"
	"sidescan data contained in a set of swath sonar data files.\n"
	"This program uses one of four algorithms (gaussian weighted mean,\n"
	"median filter, minimum filter, maximum filter) to grid regions\n"
	"covered swaths and then fills in gaps between\n"
	"the swaths (to the degree specified by the user) using a minimum\n"
	"curvature algorithm.  Algorithm 9 (-F9) grids bathymetry or topography\n"
	"with CUBE, the Combined Uncertainty and Bathymetric Estimator.";
static const char usage_message[] =
	"mbgrid   -Ifilelist -Oroot [-Adatatype -Bborder -Cclip[/mode] -Dxdim/ydim\n"
	"          -Edx[/dy][/units][!]  -Fmode[/threshold]\n"
	"          -F9[+o<order>][+m<method>][+u<tvu_a>/<tvu_b>/<thu_a>/<thu_b>][+v<variance>] [--cube-*]\n"
	"          -Ggridkind -Jprojection\n"
	"          -Kbackground -Llonflip -M -N -Ppings -Q  -Rwest/east/south/north\n"
	"          -Rfactor  -Sspeed  -Ttension  -Utime  -V -Wscale -Xextend\n"
	"          -Yshift_x/shift_y[/shift_mode]]";

/*--------------------------------------------------------------------*/
/* approximate error function altered from numerical recipes */
static double mbgrid_erf(double x) {
	const double z = fabs(x);
	const double t = 1.0 / (1.0 + 0.5 * z);
	double erfc_d = t * exp(-z * z - 1.26551223 + t * (1.00002368 + t * (0.37409196 + t * (0.09678418 + t * (-0.18628806 +
	                t * (0.27886807 + t * (-1.13520398 + t * (1.48851587 + t * (-0.82215223 + t * 0.17087277)))))))));
	erfc_d = x >= 0.0 ? erfc_d : 2.0 - erfc_d;
	return 1.0 - erfc_d;
}

/*--------------------------------------------------------------------*/
/* write_ascii — write output grid to an ascii file */
static int write_ascii(int verbose, char *outfile, float *grid, int nx, int ny, double xmin, double xmax,
					   double ymin, double ymax, double dx, double dy, int *error) {
	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  Function <%s> called\n", __func__);
		fprintf(stderr, "dbg2  Input arguments:\n");
		fprintf(stderr, "dbg2       verbose:    %d\n", verbose);
		fprintf(stderr, "dbg2       outfile:    %s\n", outfile);
		fprintf(stderr, "dbg2       grid:       %p\n", (void *)grid);
		fprintf(stderr, "dbg2       nx:         %d\n", nx);
		fprintf(stderr, "dbg2       ny:         %d\n", ny);
		fprintf(stderr, "dbg2       xmin:       %f\n", xmin);
		fprintf(stderr, "dbg2       xmax:       %f\n", xmax);
		fprintf(stderr, "dbg2       ymin:       %f\n", ymin);
		fprintf(stderr, "dbg2       ymax:       %f\n", ymax);
		fprintf(stderr, "dbg2       dx:         %f\n", dx);
		fprintf(stderr, "dbg2       dy:         %f\n", dy);
	}

	int status = MB_SUCCESS;
	FILE *fp = fopen(outfile, "w");
	if (fp == NULL) {
		*error = MB_ERROR_OPEN_FAIL;
		status = MB_FAILURE;
	} else {
		fprintf(fp, "grid created by program MBGRID\n");
		char user[256], host[256], date[32];
		status = mb_user_host_date(verbose, user, host, date, error);
		fprintf(fp, "program run by %s on %s at %s\n", user, host, date);
		fprintf(fp, "%d %d\n%f %f %f %f\n", nx, ny, xmin, xmax, ymin, ymax);
		for (int i = 0; i < nx * ny; i++) {
			fprintf(fp, "%13.5g ", grid[i]);
			if ((i + 1) % 6 == 0)
				fprintf(fp, "\n");
		}
		if ((nx * ny) % 6 != 0)
			fprintf(fp, "\n");
		fclose(fp);
	}

	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  MBIO function <%s> completed\n", __func__);
		fprintf(stderr, "dbg2  Return values:\n");
		fprintf(stderr, "dbg2       error:      %d\n", *error);
		fprintf(stderr, "dbg2  Return status:\n");
		fprintf(stderr, "dbg2       status:     %d\n", status);
	}
	return status;
}

/*--------------------------------------------------------------------*/
/* write_arcascii — write output grid to an Arc/Info ascii file */
static int write_arcascii(int verbose, char *outfile, float *grid, int nx, int ny, double xmin, double xmax,
						  double ymin, double ymax, double dx, double dy, double nodata, int *error) {
	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  Function <%s> called\n", __func__);
		fprintf(stderr, "dbg2  Input arguments:\n");
		fprintf(stderr, "dbg2       verbose:    %d\n", verbose);
		fprintf(stderr, "dbg2       outfile:    %s\n", outfile);
		fprintf(stderr, "dbg2       grid:       %p\n", (void *)grid);
		fprintf(stderr, "dbg2       nx:         %d\n", nx);
		fprintf(stderr, "dbg2       ny:         %d\n", ny);
		fprintf(stderr, "dbg2       xmin:       %f\n", xmin);
		fprintf(stderr, "dbg2       xmax:       %f\n", xmax);
		fprintf(stderr, "dbg2       ymin:       %f\n", ymin);
		fprintf(stderr, "dbg2       ymax:       %f\n", ymax);
		fprintf(stderr, "dbg2       dx:         %f\n", dx);
		fprintf(stderr, "dbg2       dy:         %f\n", dy);
		fprintf(stderr, "dbg2       nodata:     %f\n", nodata);
	}

	int status = MB_SUCCESS;
	FILE *fp = fopen(outfile, "w");
	if (fp == NULL) {
		*error = MB_ERROR_OPEN_FAIL;
		status = MB_FAILURE;
	} else {
		fprintf(fp, "ncols %d\n", nx);
		fprintf(fp, "nrows %d\n", ny);
		fprintf(fp, "xllcorner %.10g\n", xmin - 0.5 * dx);
		fprintf(fp, "yllcorner %.10g\n", ymin - 0.5 * dy);
		fprintf(fp, "cellsize %.10g\n", dx);
		fprintf(fp, "nodata_value -99999\n");
		for (int j = 0; j < ny; j++) {
			for (int i = 0; i < nx; i++) {
				const int k = i * ny + (ny - 1 - j);
				if (grid[k] == nodata)
					fprintf(fp, "-99999 ");
				else
					fprintf(fp, "%f ", grid[k]);
			}
			fprintf(fp, "\n");
		}
		fclose(fp);
	}

	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  MBIO function <%s> completed\n", __func__);
		fprintf(stderr, "dbg2  Return values:\n");
		fprintf(stderr, "dbg2       error:      %d\n", *error);
		fprintf(stderr, "dbg2  Return status:\n");
		fprintf(stderr, "dbg2       status:     %d\n", status);
	}
	return status;
}

/*--------------------------------------------------------------------*/
/* write_oldgrd — write output grid to a GMT v1 binary grd file */
static int write_oldgrd(int verbose, char *outfile, float *grid, int nx, int ny, double xmin, double xmax,
						double ymin, double ymax, double dx, double dy, int *error) {
	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  Function <%s> called\n", __func__);
		fprintf(stderr, "dbg2  Input arguments:\n");
		fprintf(stderr, "dbg2       verbose:    %d\n", verbose);
		fprintf(stderr, "dbg2       outfile:    %s\n", outfile);
		fprintf(stderr, "dbg2       grid:       %p\n", (void *)grid);
		fprintf(stderr, "dbg2       nx:         %d\n", nx);
		fprintf(stderr, "dbg2       ny:         %d\n", ny);
		fprintf(stderr, "dbg2       xmin:       %f\n", xmin);
		fprintf(stderr, "dbg2       xmax:       %f\n", xmax);
		fprintf(stderr, "dbg2       ymin:       %f\n", ymin);
		fprintf(stderr, "dbg2       ymax:       %f\n", ymax);
		fprintf(stderr, "dbg2       dx:         %f\n", dx);
		fprintf(stderr, "dbg2       dy:         %f\n", dy);
	}

	int status = MB_SUCCESS;
	FILE *fp = fopen(outfile, "wb");
	if (fp == NULL) {
		*error = MB_ERROR_OPEN_FAIL;
		status = MB_FAILURE;
	} else {
		fwrite((char *)&nx, 1, 4, fp);
		fwrite((char *)&ny, 1, 4, fp);
		fwrite((char *)&xmin, 1, 8, fp);
		fwrite((char *)&xmax, 1, 8, fp);
		fwrite((char *)&ymin, 1, 8, fp);
		fwrite((char *)&ymax, 1, 8, fp);
		fwrite((char *)&dx, 1, 8, fp);
		fwrite((char *)&dy, 1, 8, fp);
		fwrite((char *)grid, nx * ny, 4, fp);
		fclose(fp);
	}

	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  MBIO function <%s> completed\n", __func__);
		fprintf(stderr, "dbg2  Return values:\n");
		fprintf(stderr, "dbg2       error:      %d\n", *error);
		fprintf(stderr, "dbg2  Return status:\n");
		fprintf(stderr, "dbg2       status:     %d\n", status);
	}
	return status;
}

/*--------------------------------------------------------------------*/
/* mbgrid_weight — integrated weight over a bin given the footprint of a sounding */
static int mbgrid_weight(int verbose, double foot_a, double foot_b, double pcx, double pcy, double dx, double dy,
						 double *px, double *py, double *weight, int *use, int *error) {
	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  Function <%s> called\n", __func__);
		fprintf(stderr, "dbg2  Input arguments:\n");
		fprintf(stderr, "dbg2       verbose:    %d\n", verbose);
		fprintf(stderr, "dbg2       foot_a:     %f\n", foot_a);
		fprintf(stderr, "dbg2       foot_b:     %f\n", foot_b);
		fprintf(stderr, "dbg2       pcx:        %f\n", pcx);
		fprintf(stderr, "dbg2       pcy:        %f\n", pcy);
		fprintf(stderr, "dbg2       dx:         %f\n", dx);
		fprintf(stderr, "dbg2       dy:         %f\n", dy);
		fprintf(stderr, "dbg2       p1 x:       %f\n", px[0]);
		fprintf(stderr, "dbg2       p1 y:       %f\n", py[0]);
		fprintf(stderr, "dbg2       p2 x:       %f\n", px[1]);
		fprintf(stderr, "dbg2       p2 y:       %f\n", py[1]);
		fprintf(stderr, "dbg2       p3 x:       %f\n", px[2]);
		fprintf(stderr, "dbg2       p3 y:       %f\n", py[2]);
		fprintf(stderr, "dbg2       p4 x:       %f\n", px[3]);
		fprintf(stderr, "dbg2       p4 y:       %f\n", py[3]);
	}

	/* The weighting function is
		w(x, y) = (1 / (PI * a * b)) * exp(-(x**2/a**2 + y**2/b**2))
		in the footprint coordinate system, where the x axis
		is along the horizontal projection of the beam and the
		y axix is perpendicular to that. */

	const double fa = foot_a;
	const double fb = foot_b;
	*weight = 0.25 * (mbgrid_erf((pcx + dx) / fa) - mbgrid_erf((pcx - dx) / fa)) *
			  (mbgrid_erf((pcy + dy) / fb) - mbgrid_erf((pcy - dy) / fb));

	if (*weight > 0.05) {
		*use = MBGRID_USE_YES;
	} else {
		*use = MBGRID_USE_NO;
		for (int i = 0; i < 4; i++) {
			const double ang = RTD * atan2(py[i], px[i]);
			const double xe = foot_a * cos(DTR * ang);
			const double ye = foot_b * sin(DTR * ang);
			const double ratio = sqrt((px[i] * px[i] + py[i] * py[i]) / (xe * xe + ye * ye));
			if (ratio <= 1.0)
				*use = MBGRID_USE_YES;
			else if (ratio <= 2.0)
				*use = MBGRID_USE_CONDITIONAL;
		}
	}

	const int status = MB_SUCCESS;

	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  MBIO function <%s> completed\n", __func__);
		fprintf(stderr, "dbg2  Return values:\n");
		fprintf(stderr, "dbg2       error:      %d\n", *error);
		fprintf(stderr, "dbg2       weight:     %f\n", *weight);
		fprintf(stderr, "dbg2       use:        %d\n", *use);
		fprintf(stderr, "dbg2  Return status:\n");
		fprintf(stderr, "dbg2       status:     %d\n", status);
	}
	return status;
}

/*--------------------------------------------------------------------*/
/*
 * function mbgrid_read_spacing reads the argument dx[/dy][/units] of -E
 * (without a trailing !): a single value sets both dx and dy, and the
 * units, meters if none are given, may follow either value, after a slash
 * or right after the value; returns false if the argument cannot be read,
 * also with units on both values (10m/20m), where the second would be lost
 */
static bool mbgrid_read_spacing(const char *arg, double *dx, double *dy, char *units, size_t units_size) {
	char *end = NULL;
	const double x = strtod(arg, &end);
	if (end == arg)
		return false;
	double y = x;
	const char *rest = end;
	if (rest[0] == '/') {
		const double y_read = strtod(rest + 1, &end);
		if (end != rest + 1) {
			y = y_read;
			rest = end;
		}
	}
	if (rest[0] == '/')
		rest++;
	const char *slash = strchr(rest, '/');
	if ((rest[0] != '\0' && !isalpha((unsigned char)rest[0])) || (slash != NULL && slash[1] != '\0'))
		return false;
	*dx = x;
	*dy = y;
	snprintf(units, units_size, "%s", rest[0] != '\0' ? rest : "meters");
	return true;
}

/*--------------------------------------------------------------------*/
/*
 * function mbgrid_spacing_units sets the units of the grid spacing (-E)
 * to "meters", "km", "feet", "degrees", "arcmin" or "arcsec", converting
 * spacings in miles, nautical miles, centimeters and millimeters to meters;
 * the unit names are matched in any case, and any other word is read as
 * before, by its first letter (m meters, k km, f feet) or as degrees,
 * with a warning
 */
static void mbgrid_spacing_units(char *units, size_t units_size, double *dx, double *dy) {
	/* the unit names, matched in any case, the units they are read as, and the
	   factors that convert miles, nautical miles, cm and mm to meters */
	static const struct {
		const char *name;
		const char *units;
		double factor;
	} unit_names[] = {{"m", "meters", 1.0}, {"meter", "meters", 1.0}, {"meters", "meters", 1.0},
	                  {"metre", "meters", 1.0}, {"metres", "meters", 1.0},
	                  {"km", "km", 1.0}, {"kilometer", "km", 1.0}, {"kilometers", "km", 1.0},
	                  {"kilometre", "km", 1.0}, {"kilometres", "km", 1.0},
	                  {"ft", "feet", 1.0}, {"foot", "feet", 1.0}, {"feet", "feet", 1.0},
	                  {"mi", "meters", 1609.344}, {"mile", "meters", 1609.344}, {"miles", "meters", 1609.344},
	                  {"nmi", "meters", 1852.0}, {"cm", "meters", 0.01}, {"mm", "meters", 0.001},
	                  {"deg", "degrees", 1.0}, {"degree", "degrees", 1.0}, {"degrees", "degrees", 1.0},
	                  {"arcmin", "arcmin", 1.0}, {"arcminute", "arcmin", 1.0}, {"arcminutes", "arcmin", 1.0},
	                  {"min", "arcmin", 1.0}, {"minute", "arcmin", 1.0}, {"minutes", "arcmin", 1.0},
	                  {"arcsec", "arcsec", 1.0}, {"arcsecond", "arcsec", 1.0}, {"arcseconds", "arcsec", 1.0},
	                  {"sec", "arcsec", 1.0}, {"second", "arcsec", 1.0}, {"seconds", "arcsec", 1.0}};

	/* the word in lower case, cut short if longer than any unit name */
	char word[16];
	size_t n = 0;
	for (; n < sizeof(word) - 1 && units[n] != '\0'; n++)
		word[n] = (char)tolower((unsigned char)units[n]);
	word[n] = '\0';

	if (units[n] == '\0') {
		for (size_t i = 0; i < sizeof(unit_names) / sizeof(unit_names[0]); i++) {
			if (strcmp(word, unit_names[i].name) == 0) {
				*dx *= unit_names[i].factor;
				*dy *= unit_names[i].factor;
				snprintf(units, units_size, "%s", unit_names[i].units);
				return;
			}
		}
	}

	const char *read_as = "degrees";
	if (word[0] == 'm')
		read_as = "meters";
	else if (word[0] == 'k')
		read_as = "km";
	else if (word[0] == 'f')
		read_as = "feet";
	else if (strncmp(word, "arcmin", 6) == 0)
		read_as = "arcmin";
	else if (strncmp(word, "arcsec", 6) == 0)
		read_as = "arcsec";
	fprintf(stderr, "\nWarning: the grid spacing units \"%s\" (-E) are not known; read as %s\n", units, read_as);
	snprintf(units, units_size, "%s", read_as);
}

/*--------------------------------------------------------------------*/
/*
 * the map projection with eastings and northings in meters whatever the units
 * of the projection, which are meters_per_unit meters long
 */
static void mbgrid_proj_forward(int verbose, void *pjptr, double meters_per_unit, double lon, double lat, double *easting,
																double *northing, int *error) {
	/* geographic coordinates (no units of length): change of datum */
	if (meters_per_unit <= 0.0) {
		*easting = lon;
		*northing = lat;
		/* a position without a transformation is placed outside of any grid */
		if (mb_proj_datum_forward(verbose, pjptr, easting, northing, error) != MB_SUCCESS) {
			*northing = -91.0;
			*error = MB_ERROR_NO_ERROR;
		}
		return;
	}
	mb_proj_forward(verbose, pjptr, lon, lat, easting, northing, error);
	*easting *= meters_per_unit;
	*northing *= meters_per_unit;
}

static void mbgrid_proj_inverse(int verbose, void *pjptr, double meters_per_unit, double easting, double northing, double *lon,
																double *lat, int *error) {
	mb_proj_inverse(verbose, pjptr, easting / meters_per_unit, northing / meters_per_unit, lon, lat, error);
}

/*--------------------------------------------------------------------*/
/*
 * warn if the PROJ library lacks files for the best conversion between WGS84 and
 * a coordinate system in an area, but not twice in a row with the same text
 */
static void mbgrid_missing_files(int verbose, char *projection, void *pjptr, double bounds[4]) {
	static char message_last[MB_COMMENT_MAXLINE] = "";
	char message[MB_COMMENT_MAXLINE] = "";
	int error = MB_ERROR_NO_ERROR;
	mb_proj_missing_files(verbose, projection, pjptr, bounds, message, &error);
	if (strlen(message) > 0 && strcmp(message, message_last) != 0)
		fprintf(stderr, "\n%s", message);
	strcpy(message_last, message);
}

/* change of datum with that warning, which comes first if the change fails */
static int mbgrid_datum_init(int verbose, char *datum, double bounds[4], void **pjptr, char *datum_id, int *error) {
	const int status = mb_proj_datum_init(verbose, datum, pjptr, datum_id, error);
	mbgrid_missing_files(verbose, datum, *pjptr, bounds);
	return (status);
}

/*--------------------------------------------------------------------*/
/* Control structure for mbgrid */
struct MBGRID_CTRL {
	struct mbgrid_A { bool active; int datatype; } A;
	struct mbgrid_B { bool active; double border; } B;
	struct mbgrid_C { bool active; int clip; int clipmode; double tension; } C;
	struct mbgrid_D { bool active; int xdim, ydim; } D;
	struct mbgrid_E { bool active; char units[MB_PATH_MAXLINE]; double dx_set, dy_set; bool spacing_priority; bool set_spacing; } E;
	struct mbgrid_F { bool active; int grid_mode; double threshold;
		/* CUBE -F9: the engine's options, and +u, a 95% sounding uncertainty that replaces its model */
		struct mb_cube_options_struct cube;
		bool cube_uncertainty_set; double cube_tvu_a, cube_tvu_b, cube_thu_a, cube_thu_b; } F;
	struct mbgrid_G { bool active; char gridkindstring[MB_PATH_MAXLINE]; int gridkind; } G;
	struct mbgrid_I { bool active; char inputfile[MB_PATH_MAXLINE]; } I;
	struct mbgrid_J { bool active; char projection_pars[MB_PATH_MAXLINE]; } J;
	struct mbgrid_K { bool active; char backgroundfile[MB_PATH_MAXLINE]; int grdrasterid; } K;
	struct mbgrid_L { bool active; int lonflip; } L;
	struct mbgrid_M { bool active; bool more; } M;
	struct mbgrid_N { bool active; } N;
	struct mbgrid_O { bool active; char fileroot[MB_PATH_MAXLINE]; } O;
	struct mbgrid_P { bool active; int pings; } P;
	struct mbgrid_Q { bool active; } Q;
	struct mbgrid_R { bool active; double boundsfactor; double gbnd[4]; bool gbndset; } R;
	struct mbgrid_S { bool active; double speedmin; } S;
	struct mbgrid_T { bool active; double tension; } T;
	struct mbgrid_U { bool active; double timediff; bool check_time; bool first_in_stays; } U;
	struct mbgrid_W { bool active; double scale; } W;
	struct mbgrid_X { bool active; double extend; } X;
	struct mbgrid_Y { bool active; double shift_x, shift_y; int shift_mode; } Y;
	struct mbgrid_H { bool active; } H;
	int verbose;	/* the program's -V/-v count */
};

/*--------------------------------------------------------------------*/
static void *New_mbgrid_Ctrl(struct GMT_CTRL *GMT) {
	struct MBGRID_CTRL *Ctrl = gmt_M_memory(GMT, NULL, 1, struct MBGRID_CTRL);
	Ctrl->A.datatype = MBGRID_DATA_BATHYMETRY;
	Ctrl->C.clipmode = MBGRID_INTERP_NONE;
#ifdef USESURFACE
	Ctrl->C.tension = 0.35;
	Ctrl->T.tension = 0.35;
#else
	Ctrl->C.tension = 0.0;
	Ctrl->T.tension = 0.0;
#endif
	Ctrl->D.xdim = 101;
	Ctrl->D.ydim = 101;
	Ctrl->F.grid_mode = MBGRID_WEIGHTED_MEAN;
	Ctrl->F.threshold = 1.0;
	{
		/* the module's -F9 defaults: order 1a, the nearby single hypothesis guides the
		   selection, the posterior uncertainty is reported, and the uncertainty models use
		   the depth below the sea surface */
		int cube_error = MB_ERROR_NO_ERROR;
		mb_cube_default_options(0, &Ctrl->F.cube, &cube_error);
		mb_cube_parse_option(0, "cube-order", "1a", &Ctrl->F.cube, &cube_error);
		mb_cube_parse_option(0, "cube-extractor", "likelihood", &Ctrl->F.cube, &cube_error);
		mb_cube_parse_option(0, "cube-uncertainty", "posterior", &Ctrl->F.cube, &cube_error);
		mb_cube_parse_option(0, "cube-depth-reference", "surface", &Ctrl->F.cube, &cube_error);
	}
	Ctrl->G.gridkind = MBGRID_GMTGRD;
	strcpy(Ctrl->I.inputfile, "datalist.mb-1");
	Ctrl->P.pings = 1;
	Ctrl->S.speedmin = 0.0;
	Ctrl->U.timediff = 300.0;
	Ctrl->U.first_in_stays = true;
	Ctrl->W.scale = 1.0;
	Ctrl->X.extend = 0.0;
	Ctrl->Y.shift_mode = MBGRID_SHIFT_NONE;
	strcpy(Ctrl->O.fileroot, "grid");
	return Ctrl;
}

static void Free_mbgrid_Ctrl(struct GMT_CTRL *GMT, struct MBGRID_CTRL *Ctrl) {
	if (!Ctrl) return;
	gmt_M_free(GMT, Ctrl);
}

/*--------------------------------------------------------------------*/
/* Translation table from the program's long options to its short ones */
static struct GMT_KEYWORD_DICTIONARY module_kw[] = {
	/* separator, short_option, long_option, short_directives, long_directives, short_modifiers, long_modifiers, transproc_mask */
	{ 0, 'A', "data-type",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'B', "border",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'C', "clip",             "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'D', "dimensions",       "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'E', "spacing",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'F', "algorithm",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'G', "output-format",    "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'H', "help",             "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'I', "input",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'J', "projection",       "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'K', "background-data",  "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'L', "longitude-domain", "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'M', "extra-grids",      "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'N', "use-nan",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'O', "output",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'P', "pings",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'Q', "use-feet",         "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'R', "bounds",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'S', "speed-minimum",    "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'T', "tension",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'U', "time-difference",  "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'v', "verbose",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'W', "gaussian-scale",   "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'X', "extend",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'Y', "shift",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, '\0', "", "", "", "", "", 0 }  /* End of list marked with empty option and strings */
};

/* The CUBE long options have no short letter. The first six are the module's own and set what
   the -F9 modifiers set (+u when --cube-uncertainty holds a/b/c/d); the rest are the program's
   --cube-* options, handed to the CUBE engine as they are */
static const struct MB_GMT_LONGOPT_DEF long_options[] = {
	{"cube-iho-order", true},     /* +o */
	{"cube-method", true},        /* +m */
	{"cube-no-queue", false},     /* +q */
	{"cube-parameters", true},    /* +p */
	{"cube-uncertainty", true},   /* +u, or the program's --cube-uncertainty=sample|posterior|max */
	{"cube-variance", true},      /* +v */
	{"cube-bayes-factor", true},
	{"cube-blunder", true},
	{"cube-capture-min", true},
	{"cube-capture-scale", true},
	{"cube-context", true},
	{"cube-depth-reference", true},
	{"cube-dist-exp", true},
	{"cube-est-offset", true},
	{"cube-extractor", true},
	{"cube-horiz-scale", true},
	{"cube-iho-ccom", false},
	{"cube-iho-edition", true},
	{"cube-influence-scale", true},
	{"cube-median-length", true},
	{"cube-memory-limit", true},
	{"cube-model", true},
	{"cube-model-a", true},
	{"cube-model-b", true},
	{"cube-model-c", true},
	{"cube-order", true},
	{"cube-prediction", true},
	{"cube-prediction-hypotheses", true},
	{"cube-prediction-uncertainty", true},
	{"cube-quotient-limit", true},
	{"cube-runlength", true},
	{"cube-sigma-h", true},
	{"cube-sigma-v", true},
	{"cube-uncertainty-scale", true},
	{NULL, false}};
static const char long_modifier[] = "omqpuv";
#define MBGRID_CUBE_MODULE_LONGOPTS 6

static int usage(struct GMTAPI_CTRL *API, int level) {
	gmt_show_name_and_purpose(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_PURPOSE);
	if (level == GMT_MODULE_PURPOSE) return GMT_NOERROR;
	GMT_Message(API, GMT_TIME_NONE, "%s\n\n", help_message);
	GMT_Message(API, GMT_TIME_NONE, "usage: %s\n", usage_message);
	if (level == GMT_SYNOPSIS) return GMT_MODULE_SYNOPSIS;
	GMT_Message(API, GMT_TIME_NONE, "\n\tOPTIONS:\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-A<datatype>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-B<border>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-C<clip>[/<mode>[/<tension>]]\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-D<xdim>/<ydim>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-E<dx>[/<dy>][/<units>][!]\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-F<mode>[/<threshold>]\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-F9[+o<order>][+m<method>][+u<tvu_a>/<tvu_b>/<thu_a>/<thu_b>][+v<variance>]\n");
	GMT_Message(API, GMT_TIME_NONE, "\t   CUBE: +o IHO order exclusive|special|order1a|order1b|order2 [order1a], or any\n");
	GMT_Message(API, GMT_TIME_NONE, "\t      --cube-order name;\n");
	GMT_Message(API, GMT_TIME_NONE, "\t   +m hypothesis selection local|posterior|prior|predicted [local]; local is the\n");
	GMT_Message(API, GMT_TIME_NONE, "\t      program's likelihood rule, and predicted needs --cube-prediction;\n");
	GMT_Message(API, GMT_TIME_NONE, "\t   +u sounding uncertainty at 95%%, TVU = sqrt(a^2 + (b*depth)^2), THU = a + b*depth\n");
	GMT_Message(API, GMT_TIME_NONE, "\t      [the limits of the IHO order]; +v reported variance cube|input|max [cube],\n");
	GMT_Message(API, GMT_TIME_NONE, "\t      cube the posterior and input the sample variance.\n");
	GMT_Message(API, GMT_TIME_NONE, "\t   The program's --cube-* options are also taken; see the mbgrid manual page.\n");
	GMT_Message(API, GMT_TIME_NONE, "\t   The module's uncertainty models use the depth below the sea surface\n");
	GMT_Message(API, GMT_TIME_NONE, "\t      [--cube-depth-reference=surface].\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-G<gridkind>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-I<filelist>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-J<projection>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-K<backgroundfile>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-L<lonflip>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-M (output data density and sigma grids)\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-N (use NaN for no-data flag)\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-O<fileroot>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-P<pings>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-Q (output bathymetry in feet)\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-R<west>/<east>/<south>/<north> | -R<factor>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-S<speedmin>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-T<tension>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-U<timediff>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-W<scale>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-X<extend>\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-Y<shift_x>/<shift_y>[/<shift_mode>]\n");
	GMT_Message(API, GMT_TIME_NONE, "\t-V -H\n");
	GMT_Message(API, GMT_TIME_NONE,
		"\n\tThe program's long options are kept: --data-type --border --clip --dimensions --spacing\n"
		"\t--algorithm --output-format --input --projection --background-data --longitude-domain\n"
		"\t--extra-grids --use-nan --output --pings --use-feet --bounds --speed-minimum --tension\n"
		"\t--time-difference --gaussian-scale --extend --shift --verbose --help, and for CUBE\n"
		"\t--cube-iho-order --cube-method --cube-uncertainty=a/b/c/d --cube-variance, the module's\n"
		"\t-F9 modifiers, besides the program's --cube-* options.\n\n");
	GMT_Option(API, "V,.");
	return GMT_MODULE_USAGE;
}

/*--------------------------------------------------------------------*/
/* the CUBE modifiers of -F9: +o<order> +m<method> +u<tvu_a>/<tvu_b>/<thu_a>/<thu_b> +v<variance>,
   set as the CUBE engine's options; returns the number of errors. +q and +p, of the module's
   earlier CUBE, are taken with a warning and an error */
static unsigned int parse_cube_modifiers(struct GMTAPI_CTRL *API, struct MBGRID_CTRL *Ctrl, const char *arg) {
	unsigned int n_errors = 0;
	int cube_error = MB_ERROR_NO_ERROR;
	const char *s = strchr(arg, '+');
	while (s != NULL) {
		char item[MB_PATH_MAXLINE];
		const char *next = strchr(s + 1, '+');
		size_t len = next ? (size_t)(next - s - 1) : strlen(s + 1);
		if (len >= sizeof(item)) len = sizeof(item) - 1;
		memcpy(item, s + 1, len);
		item[len] = '\0';
		const char *val = item + 1;
		switch (item[0]) {
			case 'o': {
				/* order1a is the engine's 1a; its own names (edition 4: 1, 2, 3) are taken too */
				const char *order = strncmp(val, "order", 5) == 0 ? val + 5 : val;
				if (mb_cube_parse_option(0, "cube-order", order, &Ctrl->F.cube, &cube_error) != MB_SUCCESS) {
					GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F9+o: invalid IHO order %s\n", val);
					n_errors++;
				}
				break;
			}
			case 'm': {
				/* local: the nearby single hypothesis node guides, the engine's likelihood rule */
				const char *extractor = strcmp(val, "local") == 0 ? "likelihood" : val;
				if (mb_cube_parse_option(0, "cube-extractor", extractor, &Ctrl->F.cube, &cube_error) != MB_SUCCESS) {
					GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F9+m: invalid CUBE method %s\n", val);
					n_errors++;
				}
				break;
			}
			case 'u':
				if (sscanf(val, "%lf/%lf/%lf/%lf", &Ctrl->F.cube_tvu_a, &Ctrl->F.cube_tvu_b, &Ctrl->F.cube_thu_a, &Ctrl->F.cube_thu_b) == 4 &&
				    Ctrl->F.cube_tvu_a >= 0.0 && Ctrl->F.cube_tvu_b >= 0.0 && Ctrl->F.cube_thu_a >= 0.0 && Ctrl->F.cube_thu_b >= 0.0 &&
				    (Ctrl->F.cube_tvu_a > 0.0 || Ctrl->F.cube_tvu_b > 0.0))
					Ctrl->F.cube_uncertainty_set = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F9+u: invalid sounding uncertainty %s\n", val); n_errors++; }
				break;
			case 'v': {
				/* cube: the posterior variance; input: the variance of the soundings */
				const char *mode = NULL;
				if (strcmp(val, "cube") == 0) mode = "posterior";
				else if (strcmp(val, "input") == 0) mode = "sample";
				else if (strcmp(val, "max") == 0) mode = "max";
				if (mode == NULL || mb_cube_parse_option(0, "cube-uncertainty", mode, &Ctrl->F.cube, &cube_error) != MB_SUCCESS) {
					GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F9+v: invalid variance selection %s\n", val);
					n_errors++;
				}
				break;
			}
			case 'p':
				GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F9+p: bathycube parameter files are no longer read; "
				           "give the parameters as --cube-* options\n");
				n_errors++;
				break;
			case 'q':
				GMT_Report(API, GMT_MSG_WARNING, "-F9+q ignored: CUBE always runs its median pre-filter queue "
				           "[--cube-median-length=%d]\n", Ctrl->F.cube.param.median_length);
				break;
			default:
				GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F9: unknown modifier +%s\n", item);
				n_errors++;
				break;
		}
		s = next;
	}
	return n_errors;
}

/*--------------------------------------------------------------------*/
static int parse_mbgrid(struct GMT_CTRL *GMT, struct MBGRID_CTRL *Ctrl, struct GMT_OPTION *options) {
	unsigned int n_errors = 0;
	struct GMT_OPTION *opt = NULL;
	struct GMTAPI_CTRL *API = GMT->parent;

	for (opt = options; opt; opt = opt->next) {
		int n;
		if (opt->option == MB_GMT_LONGOPT) {	/* a CUBE long option: a -F9 modifier or an engine option */
			const char *value;
			char modifier[MB_PATH_MAXLINE];
			const int k = mb_gmt_long_option(opt, long_options, &value);
			if (k < 0) {
				GMT_Report(API, GMT_MSG_ERROR, "Option --%s %s\n", opt->arg, k == -2 ? "requires an argument" : "is not recognized");
				n_errors++;
				continue;
			}
			/* --cube-uncertainty is the module's +u when it holds a/b/c/d, else the program's */
			if (k < MBGRID_CUBE_MODULE_LONGOPTS && (long_modifier[k] != 'u' || strchr(value, '/') != NULL)) {
				snprintf(modifier, sizeof(modifier), "+%c%s", long_modifier[k], value);
				n_errors += parse_cube_modifiers(API, Ctrl, modifier);
			}
			else {
				int cube_error = MB_ERROR_NO_ERROR;
				if (mb_cube_parse_option(0, long_options[k].name, long_options[k].has_arg ? value : NULL, &Ctrl->F.cube,
				                         &cube_error) != MB_SUCCESS) {
					GMT_Report(API, GMT_MSG_ERROR, "Invalid CUBE option: --%s%s%s\n", long_options[k].name,
					           long_options[k].has_arg ? "=" : "", value);
					n_errors++;
				}
			}
			continue;
		}
		switch (opt->option) {
			case '<':
				Ctrl->I.active = true;
				strncpy(Ctrl->I.inputfile, opt->arg, MB_PATH_MAXLINE - 1);
				break;

			case 'a':
			case 'A':
				n = sscanf(opt->arg, "%d", &Ctrl->A.datatype);
				if (n > 0) Ctrl->A.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -A option\n"); n_errors++; }
				break;

			case 'b':
			case 'B':
				n = sscanf(opt->arg, "%lf", &Ctrl->B.border);
				if (n > 0) Ctrl->B.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -B option\n"); n_errors++; }
				break;

			case 'c':
			case 'C':
				Ctrl->C.active = true;
				n = sscanf(opt->arg, "%d/%d/%lf", &Ctrl->C.clip, &Ctrl->C.clipmode, &Ctrl->C.tension);
				if (n < 1)
					Ctrl->C.clipmode = MBGRID_INTERP_NONE;
				else if (n == 1 && Ctrl->C.clip > 0)
					Ctrl->C.clipmode = MBGRID_INTERP_GAP;
				else if (n == 1)
					Ctrl->C.clipmode = MBGRID_INTERP_NONE;
				else if (Ctrl->C.clip > 0 && Ctrl->C.clipmode < 0)
					Ctrl->C.clipmode = MBGRID_INTERP_GAP;
				else if (Ctrl->C.clipmode >= 3)
					Ctrl->C.clipmode = MBGRID_INTERP_ALL;
				if (n < 3) {
#ifdef USESURFACE
					Ctrl->C.tension = 0.35;
#else
					Ctrl->C.tension = 0.0;
#endif
				}
				break;

			case 'd':
			case 'D':
				n = sscanf(opt->arg, "%d/%d", &Ctrl->D.xdim, &Ctrl->D.ydim);
				if (n > 0) Ctrl->D.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -D option\n"); n_errors++; }
				break;

			case 'e':
			case 'E':
				if (opt->arg[strlen(opt->arg) - 1] == '!') {
					Ctrl->E.spacing_priority = true;
					opt->arg[strlen(opt->arg) - 1] = '\0';
				}
				if (mbgrid_read_spacing(opt->arg, &Ctrl->E.dx_set, &Ctrl->E.dy_set, Ctrl->E.units, sizeof(Ctrl->E.units))) {
					Ctrl->E.active = true;
					Ctrl->E.set_spacing = true;
				} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -E option\n"); n_errors++; }
				break;

			case 'f':
			case 'F': {
				int tmp;
				double dvalue;
				n = sscanf(opt->arg, "%d/%lf", &tmp, &dvalue);
				if (n > 0) {
					Ctrl->F.grid_mode = tmp;
					Ctrl->F.active = true;
					if (n == 2) {
						if (Ctrl->F.grid_mode == MBGRID_MINIMUM_FILTER) {
							Ctrl->F.threshold = dvalue;
							Ctrl->F.grid_mode = MBGRID_MINIMUM_WEIGHTED_MEAN;
						} else if (Ctrl->F.grid_mode == MBGRID_MAXIMUM_FILTER) {
							Ctrl->F.threshold = dvalue;
							Ctrl->F.grid_mode = MBGRID_MAXIMUM_WEIGHTED_MEAN;
						} else {
							Ctrl->F.threshold = dvalue;
						}
					}
					if (Ctrl->F.grid_mode == MBGRID_CUBE)
						n_errors += parse_cube_modifiers(API, Ctrl, opt->arg);
					else if (strchr(opt->arg, '+') != NULL) {
						GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F option: modifiers apply to -F9 (CUBE) only\n");
						n_errors++;
					}
				} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -F option\n"); n_errors++; }
				break;
			}

			case 'g':
			case 'G':
				if (opt->arg[0] == '=') {
					Ctrl->G.gridkind = MBGRID_GMTGRD;
					snprintf(Ctrl->G.gridkindstring, sizeof(Ctrl->G.gridkindstring), "%s", opt->arg);
					Ctrl->G.active = true;
				} else {
					int tmp;
					int nscan = sscanf(opt->arg, "%d", &tmp);
					if (nscan == 1 && tmp >= 1 && tmp <= 4) {
						Ctrl->G.gridkind = tmp;
						if (Ctrl->G.gridkind == MBGRID_CDFGRD) {
							Ctrl->G.gridkind = MBGRID_GMTGRD;
							Ctrl->G.gridkindstring[0] = '\0';
						}
						Ctrl->G.active = true;
					} else if (opt->arg[0] == 'n' || opt->arg[0] == 'c' || opt->arg[0] == 'b' ||
							   opt->arg[0] == 'r' || opt->arg[0] == 's' || opt->arg[0] == 'a' ||
							   opt->arg[0] == 'e' || opt->arg[0] == 'g') {
						snprintf(Ctrl->G.gridkindstring, sizeof(Ctrl->G.gridkindstring), "=%s", opt->arg);
						Ctrl->G.gridkind = MBGRID_GMTGRD;
						Ctrl->G.active = true;
					} else {
						GMT_Report(API, GMT_MSG_NORMAL, "Invalid gridkind option: -G%s\n", opt->arg);
						{ GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
					}
				}
				break;

			case 'i':
			case 'I':
				if (!gmt_access(GMT, opt->arg, R_OK)) {
					strncpy(Ctrl->I.inputfile, opt->arg, MB_PATH_MAXLINE - 1);
					Ctrl->I.active = true;
				} else {
					GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -I option: cannot access file %s\n", opt->arg);
					{ GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
				}
				break;

			case 'j':
			case 'J':
				n = sscanf(mb_gmt_projection(opt->arg), "%1023s", Ctrl->J.projection_pars);
				if (n > 0) Ctrl->J.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -J option\n"); n_errors++; }
				break;

			case 'k':
			case 'K':
				n = snprintf(Ctrl->K.backgroundfile, sizeof(Ctrl->K.backgroundfile), "%s", opt->arg);
				if (n > 0) {
					Ctrl->K.active = true;
					if ((Ctrl->K.grdrasterid = (int)strtol(Ctrl->K.backgroundfile, NULL, 10)) <= 0)
						Ctrl->K.grdrasterid = -1;
				} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -K option\n"); n_errors++; }
				break;

			case 'l':
			case 'L':
				n = sscanf(opt->arg, "%d", &Ctrl->L.lonflip);
				if (n > 0) Ctrl->L.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -L option\n"); n_errors++; }
				break;

			case 'm':
			case 'M':
				Ctrl->M.active = true;
				Ctrl->M.more = true;
				break;

			case 'n':
			case 'N':
				Ctrl->N.active = true;
				break;

			case 'o':
			case 'O':
				n = snprintf(Ctrl->O.fileroot, sizeof(Ctrl->O.fileroot), "%s", opt->arg);
				if (n > 0) Ctrl->O.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -O option\n"); n_errors++; }
				break;

			case 'p':
			case 'P':
				n = sscanf(opt->arg, "%d", &Ctrl->P.pings);
				if (n > 0) Ctrl->P.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -P option\n"); n_errors++; }
				break;

			case 'q':
			case 'Q':
				Ctrl->Q.active = true;
				break;

			case 'r':
			case 'R':
				Ctrl->R.active = true;
				if (strchr(opt->arg, '/') == NULL) {
					sscanf(opt->arg, "%lf", &Ctrl->R.boundsfactor);
					if (Ctrl->R.boundsfactor <= 1.0) Ctrl->R.boundsfactor = 0.0;
				} else {
					mb_get_bounds(opt->arg, Ctrl->R.gbnd);
					Ctrl->R.gbndset = true;
				}
				break;

			case 's':
			case 'S':
				n = sscanf(opt->arg, "%lf", &Ctrl->S.speedmin);
				if (n > 0) Ctrl->S.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -S option\n"); n_errors++; }
				break;

			case 't':
			case 'T':
				n = sscanf(opt->arg, "%lf", &Ctrl->T.tension);
				if (n > 0) Ctrl->T.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -T option\n"); n_errors++; }
				break;

			case 'u':
			case 'U':
				n = sscanf(opt->arg, "%lf", &Ctrl->U.timediff);
				if (n > 0) {
					Ctrl->U.active = true;
					Ctrl->U.timediff *= 60;
					Ctrl->U.check_time = true;
					if (Ctrl->U.timediff < 0.0) {
						Ctrl->U.timediff = fabs(Ctrl->U.timediff);
						Ctrl->U.first_in_stays = false;
					} else {
						Ctrl->U.first_in_stays = true;
					}
				} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -U option\n"); n_errors++; }
				break;

			case 'w':
			case 'W':
				n = sscanf(opt->arg, "%lf", &Ctrl->W.scale);
				if (n > 0) Ctrl->W.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -W option\n"); n_errors++; }
				break;

			case 'x':
			case 'X':
				n = sscanf(opt->arg, "%lf", &Ctrl->X.extend);
				if (n > 0) Ctrl->X.active = true;
				else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -X option\n"); n_errors++; }
				break;

			case 'y':
			case 'Y':
				n = sscanf(opt->arg, "%lf/%lf/%d", &Ctrl->Y.shift_x, &Ctrl->Y.shift_y, &Ctrl->Y.shift_mode);
				if (n >= 2) {
					Ctrl->Y.active = true;
					if (n == 2) Ctrl->Y.shift_mode = MBGRID_SHIFT_BOUNDS;
				} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -Y option\n"); n_errors++; }
				break;

			case 'v':
			case 'V':
				Ctrl->verbose++;
				break;

			case 'h':
			case 'H':
				Ctrl->H.active = true;
				break;

			default:
				n_errors += gmt_default_option_error(GMT, opt);
				break;
		}
	}

	return (n_errors ? GMT_PARSE_ERROR : GMT_OK);
}

/*--------------------------------------------------------------------*/
/* CUBE -F9: insert one sounding, at (x, y) in metres from the working grid origin, with depth
   positive down and h the depth below the sonar or the sea surface used by the uncertainty
   model. With +u the sounding uncertainty is the given 95% TVU and THU, else the engine's
   model; *nused returns the number of nodes the sounding reached */
static int mbgrid_cube_insert(int verbose, void *cube_ptr, const struct mb_cube_options_struct *cube, bool uncertainty_set,
                              double tvu_a, double tvu_b, double thu_a, double thu_b, double x, double y, double depth,
                              double h, int *nused, int *error) {
	double var_depth;
	double var_horiz;
	h = fabs(h);
	if (uncertainty_set) {
		const double sigma_v = sqrt(tvu_a * tvu_a + tvu_b * tvu_b * h * h) / 1.96;
		const double sigma_h = (thu_a + thu_b * h) / 1.96;
		var_depth = sigma_v * sigma_v;
		var_horiz = sigma_h * sigma_h;
	}
	else {
		mb_cube_sounding_variance(verbose, cube, h, &var_depth, &var_horiz, error);
	}
	return mb_cube_insert(verbose, cube_ptr, x, y, depth, h, var_depth, var_horiz, nused, error);
}

#define bailout(code) {gmt_M_free_options(mode); return (code);}
#define Return(code) {mb_gmt_history_free(API, hist_argc, hist_argv); Free_mbgrid_Ctrl(GMT, Ctrl); gmt_end_module(GMT, GMT_cpy); bailout(code);}

/*--------------------------------------------------------------------*/
EXTERN_MSC int GMT_mbgrid(void *V_API, int mode, void *args);

int GMT_mbgrid(void *V_API, int mode, void *args) {
	int error = MB_ERROR_NO_ERROR;

	struct MBGRID_CTRL *Ctrl = NULL;
	struct GMT_CTRL *GMT = NULL, *GMT_cpy = NULL;
	struct GMT_OPTION *options = NULL;
	struct GMTAPI_CTRL *API = gmt_get_api_ptr(V_API);
	char **hist_argv = NULL;	/* the command line, for the grids' history (the program's argc/argv) */
	int hist_argc = 0;

	if (API == NULL) return GMT_NOT_A_SESSION;
	if (mode == GMT_MODULE_PURPOSE) return usage(API, GMT_MODULE_PURPOSE);
	options = GMT_Create_Options(API, mode, args);
	if (API->error) return API->error;

	/* 1: no options is a run of the program (on datalist.mb-1) */
	if ((error = gmt_report_usage(API, options, 1, usage)) != GMT_NOERROR) bailout(error);

	/* the program's CUBE long options (no short letter) kept out of the keyword translation and of
	   GMT's --PAR=value handling */
	mb_gmt_mark_long_options(API, &options, long_options);
#if GMT_MAJOR_VERSION >= 6
	if ((GMT = gmt_init_module(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_KEYS, THIS_MODULE_NEEDS, module_kw, &options, &GMT_cpy)) == NULL) bailout(API->error);
#else
	GMT = gmt_begin_module(API, THIS_MODULE_LIB, THIS_MODULE_NAME, &GMT_cpy);
#endif
	if (GMT_Parse_Common(API, THIS_MODULE_OPTIONS, options)) Return(API->error);

	Ctrl = (struct MBGRID_CTRL *)New_mbgrid_Ctrl(GMT);
	if ((error = parse_mbgrid(GMT, Ctrl, options))) Return (error);
	if (Ctrl->H.active) Return(usage(API, GMT_USAGE));
	hist_argc = mb_gmt_history_args(API, options, THIS_MODULE_NAME, &hist_argv);

	/* MBIO status variables */
	int verbose = Ctrl->verbose;
	int status = MB_SUCCESS;
	int memclear_error = MB_ERROR_NO_ERROR;
	char *message = NULL;

	/* MBIO read control parameters from defaults */
	int format;
	int pings;
	int lonflip;
	double bounds[4];
	int btime_i[7];
	int etime_i[7];
	double speedmin;
	double timegap;
	status = mb_defaults(verbose, &format, &pings, &lonflip, bounds, btime_i, etime_i, &speedmin, &timegap);

	/* Pull control values from Ctrl */
	int datatype = Ctrl->A.datatype;
	double border = Ctrl->B.border;
	bool setborder = Ctrl->B.active;
	char gridkindstring[MB_PATH_MAXLINE];
	strcpy(gridkindstring, Ctrl->G.gridkindstring);
	int clip = Ctrl->C.clip;
	int xdim = Ctrl->D.xdim;
	int ydim = Ctrl->D.ydim;
	char fileroot[MB_PATH_MAXLINE];
	strcpy(fileroot, Ctrl->O.fileroot);
	char projection_id[MB_PATH_MAXLINE] = "Geographic";
	double gbnd[4];
	gbnd[0] = Ctrl->R.gbnd[0];
	gbnd[1] = Ctrl->R.gbnd[1];
	gbnd[2] = Ctrl->R.gbnd[2];
	gbnd[3] = Ctrl->R.gbnd[3];
	bool gbndset = Ctrl->R.gbndset;
	double scale = Ctrl->W.scale;
	double extend = Ctrl->X.extend;
	int shift_mode = Ctrl->Y.shift_mode;
	double shift_x = Ctrl->Y.shift_x;
	double shift_y = Ctrl->Y.shift_y;
	double shift_lon = 0.0;
	double shift_lat = 0.0;
	bool first_in_stays = Ctrl->U.first_in_stays;
	bool check_time = Ctrl->U.check_time;
	double timediff = Ctrl->U.active ? Ctrl->U.timediff : 300.0;
	double tension = Ctrl->T.active ? Ctrl->T.tension : Ctrl->C.tension;
	double boundsfactor = Ctrl->R.boundsfactor;
	bool bathy_in_feet = Ctrl->Q.active;
	bool more = Ctrl->M.more;
	bool use_NaN = Ctrl->N.active;
	int grdrasterid = Ctrl->K.grdrasterid;
	char projection_pars[MB_PATH_MAXLINE];
	strcpy(projection_pars, Ctrl->J.projection_pars);
	bool projection_pars_f = Ctrl->J.active;
	char filelist[MB_PATH_MAXLINE];
	strcpy(filelist, Ctrl->I.inputfile);
	char backgroundfile[MB_PATH_MAXLINE];
	strcpy(backgroundfile, Ctrl->K.backgroundfile);
	int gridkind = Ctrl->G.gridkind;
	double minormax_weighted_mean_threshold = Ctrl->F.threshold;
	int grid_mode = Ctrl->F.grid_mode;
	/* CUBE -F9 controls: the engine's options, and +u, the a priori sounding uncertainty at 95%
	   confidence in the IHO S-44 form TVU = sqrt(a^2 + (b*depth)^2), THU = a + b*depth, which
	   replaces the engine's uncertainty model when given */
	struct mb_cube_options_struct *cube = &Ctrl->F.cube;
	bool cube_uncertainty_set = Ctrl->F.cube_uncertainty_set;
	double cube_tvu_a = Ctrl->F.cube_tvu_a;
	double cube_tvu_b = Ctrl->F.cube_tvu_b;
	double cube_thu_a = Ctrl->F.cube_thu_a;
	double cube_thu_b = Ctrl->F.cube_thu_b;
	double cube_dx = 0.0;
	double cube_dy = 0.0;
	double cube_memory = 0.0;
	float *cube_ratio = NULL;   /* hypothesis strength, for the -M output */
	float *cube_nhyp = NULL;    /* number of hypotheses, for the -M output */
	bool set_spacing = Ctrl->E.set_spacing;
	char units[MB_PATH_MAXLINE];
	strcpy(units, Ctrl->E.active ? Ctrl->E.units : "");
	double dx_set = Ctrl->E.dx_set;
	double dy_set = Ctrl->E.dy_set;
	bool spacing_priority = Ctrl->E.spacing_priority;
	bool set_dimensions = (Ctrl->D.active && Ctrl->D.xdim > 0 && Ctrl->D.ydim > 0);
	int clipmode = Ctrl->C.clipmode;
	if (Ctrl->L.active) lonflip = Ctrl->L.lonflip;
	if (Ctrl->P.active) pings = Ctrl->P.pings;
	if (Ctrl->S.active) speedmin = Ctrl->S.speedmin;

	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  Program <%s>\n", THIS_MODULE_NAME);
		fprintf(stderr, "dbg2  MB-system Version %s\n", MB_VERSION);
		fprintf(stderr, "dbg2  Control Parameters:\n");
		fprintf(stderr, "dbg2       verbose:              %d\n", verbose);
		fprintf(stderr, "dbg2       pings:                %d\n", pings);
		fprintf(stderr, "dbg2       lonflip:              %d\n", lonflip);
		fprintf(stderr, "dbg2       speedmin:             %f\n", speedmin);
		fprintf(stderr, "dbg2       timegap:              %f\n", timegap);
		fprintf(stderr, "dbg2       file list:            %s\n", filelist);
		fprintf(stderr, "dbg2       output file root:     %s\n", fileroot);
		fprintf(stderr, "dbg2       grid x dimension:     %d\n", xdim);
		fprintf(stderr, "dbg2       grid y dimension:     %d\n", ydim);
		fprintf(stderr, "dbg2       grid bounds[0..3]:    %f %f %f %f\n", gbnd[0], gbnd[1], gbnd[2], gbnd[3]);
		fprintf(stderr, "dbg2       boundsfactor:         %f\n", boundsfactor);
		fprintf(stderr, "dbg2       clipmode:             %d\n", clipmode);
		fprintf(stderr, "dbg2       clip:                 %d\n", clip);
		fprintf(stderr, "dbg2       tension:              %f\n", tension);
		fprintf(stderr, "dbg2       grdraster background: %d\n", grdrasterid);
		fprintf(stderr, "dbg2       backgroundfile:       %s\n", backgroundfile);
		fprintf(stderr, "dbg2       more:                 %d\n", more);
		fprintf(stderr, "dbg2       use_NaN:              %d\n", use_NaN);
		fprintf(stderr, "dbg2       grid_mode:            %d\n", grid_mode);
		fprintf(stderr, "dbg2       cube->iho_edition:    %d\n", cube->iho_edition);
		fprintf(stderr, "dbg2       cube->iho_ccom:       %d\n", cube->iho_ccom);
		fprintf(stderr, "dbg2       cube->iho_order:      %s\n", cube->iho_order);
		fprintf(stderr, "dbg2       cube->model:          %d\n", cube->model);
		fprintf(stderr, "dbg2       cube->extractor:      %d\n", cube->param.extractor);
		fprintf(stderr, "dbg2       cube->uncertainty_mode: %d\n", cube->param.uncertainty_mode);
		fprintf(stderr, "dbg2       cube->median_length:  %d\n", cube->param.median_length);
		fprintf(stderr, "dbg2       cube->depth_below_sonar: %d\n", cube->depth_below_sonar);
		fprintf(stderr, "dbg2       cube->prediction:     %d\n", cube->prediction);
		fprintf(stderr, "dbg2       cube_uncertainty_set: %d\n", cube_uncertainty_set);
		fprintf(stderr, "dbg2       cube_tvu_a/b:         %f %f\n", cube_tvu_a, cube_tvu_b);
		fprintf(stderr, "dbg2       cube_thu_a/b:         %f %f\n", cube_thu_a, cube_thu_b);
		fprintf(stderr, "dbg2       data type:            %d\n", datatype);
		fprintf(stderr, "dbg2       grid format:          %d\n", gridkind);
		if (gridkind == MBGRID_GMTGRD)
			fprintf(stderr, "dbg2       gmt grid format id:   %s\n", gridkindstring);
		fprintf(stderr, "dbg2       scale:                %f\n", scale);
		fprintf(stderr, "dbg2       timediff:             %f\n", timediff);
		fprintf(stderr, "dbg2       setborder:            %d\n", setborder);
		fprintf(stderr, "dbg2       border:               %f\n", border);
		fprintf(stderr, "dbg2       extend:               %f\n", extend);
		fprintf(stderr, "dbg2       shift_mode:           %d\n", shift_mode);
		fprintf(stderr, "dbg2       shift_x:              %f\n", shift_x);
		fprintf(stderr, "dbg2       shift_y:              %f\n", shift_y);
		fprintf(stderr, "dbg2       bathy_in_feet:        %d\n", bathy_in_feet);
		fprintf(stderr, "dbg2       projection_pars:      %s\n", projection_pars);
		fprintf(stderr, "dbg2       projection_pars_f:    %d\n", projection_pars_f);
		fprintf(stderr, "dbg2       projection_id:        %s\n", projection_id);
		fprintf(stderr, "dbg2       minormax_weighted_mean_threshold: %f\n", minormax_weighted_mean_threshold);
	}

	if (verbose == 1) {
		fprintf(stderr, "\nProgram %s\n", THIS_MODULE_NAME);
		fprintf(stderr, "MB-system Version %s\n", MB_VERSION);
	}

	/* if bounds not set get bounds of input data */
	const bool bounds_from_data = !gbndset;
	if (!gbndset || (!set_spacing && !set_dimensions)) {
		struct mb_info_struct mb_info;
		int formatread = -1;
		int formatmakeinf = formatread;
		if (!mb_gmt_datalist_opens(API, verbose, filelist, formatmakeinf)) Return(GMT_RUNTIME_ERROR);
		mb_make_info_datalist(verbose, false, filelist, &formatmakeinf, &error);
		status = mb_get_info_datalist(verbose, filelist, &formatread, &mb_info, lonflip, &error);

		if (!gbndset) {
			gbnd[0] = mb_info.lon_min;
			gbnd[1] = mb_info.lon_max;
			gbnd[2] = mb_info.lat_min;
			gbnd[3] = mb_info.lat_max;
		}

		if (!set_spacing && !set_dimensions) {
			dx_set = 0.02 * mb_info.altitude_max;
			dy_set = 0.02 * mb_info.altitude_max;
			set_spacing = true;
			strcpy(units, "meters");
		}
	}

	double btime_d;
	double etime_d;
	int beams_bath;
	int beams_amp;
	int pixels_ss;
	char file[MB_PATH_MAXLINE] = "";
	bool file_in_bounds = false;
	void *mbio_ptr = NULL;
	struct mb_io_struct *mb_io_ptr = NULL;
	int topo_type;

	/* mbgrid control variables */
	void *datalist;
	double file_weight;
	int look_processed = MB_DATALIST_LOOK_UNSET;
	double dx = 0.0;
	double dy = 0.0;
	double clipvalue = NO_DATA_FLAG;
	float outclipvalue = NO_DATA_FLAG;
	int rformat;
	int pstatus;
	int astatus = MB_ALTNAV_NONE;
	char path[MB_PATH_MAXLINE] = "";
	char ppath[MB_PATH_MAXLINE] = "";
	char apath[MB_PATH_MAXLINE] = "";
	char dpath[MB_PATH_MAXLINE] = "";
	char rfile[MB_PATH_MAXLINE] = "";
	char ofile[2 * MB_PATH_MAXLINE + 100] = "";
	char dfile[MB_PATH_MAXLINE] = "";
	char plot_cmd[8 * 1024] = "";
	char qpath[4 * MB_PATH_MAXLINE] = "";
	char qpath2[4 * MB_PATH_MAXLINE] = "";
	char grdarg[3 * MB_PATH_MAXLINE + 100] = "";
	int plot_status;

	/* mbio read values */
	int rpings;
	int kind;
	int time_i[7];
	double time_d;
	double navlon;
	double navlat;
	double speed;
	double heading;
	double distance;
	double altitude;
	double sensordepth;
	char *beamflag = NULL;
	double *bath = NULL;
	double *bathlon = NULL;
	double *bathlat = NULL;
	double *amp = NULL;
	double *ss = NULL;
	double *sslon = NULL;
	double *sslat = NULL;
	char comment[MB_COMMENT_MAXLINE];

	/* lon,lat,value triples variables */
	double tlon;
	double tlat;
	double tvalue;

	/* grid variables */
	double wbnd[4], obnd[4];
	double xlon, ylat, xx, yy;
	double factor, weight, topofactor;
	int offx, offy, xtradim;
	double *grid = NULL;
	double *norm = NULL;
	double *sigma = NULL;
	double *firsttime = NULL;
	double *gridsmall = NULL;
	double *minormax = NULL;
#ifdef USESURFACE
	float *bxdata = NULL;
	float *bydata = NULL;
	float *bzdata = NULL;
	float *sxdata = NULL;
	float *sydata = NULL;
	float *szdata = NULL;
#else
	float *bdata = NULL;
	float *sdata = NULL;
	float *work1 = NULL;
	int *work2 = NULL;
	bool *work3 = NULL;
#endif
	double bdata_origin_x, bdata_origin_y;
	float *output = NULL;
	float *sgrid = NULL;
	int *cnt = NULL;
	int *num = NULL;
	double **data = NULL;
	double *value = NULL;
	int ndata, ndatafile, nbackground = 0;
	double zmin, zmax, zclip;
	int nmax;
	double smin, smax;
	int nbinset, nbinzero, nbinspline, nbinbackground;

	/* projected grid parameters */
	void *pjptr = NULL;
	double deglontokm, deglattokm;
	double mtodeglon, mtodeglat;

	/* output char strings */
	char xlabel[MB_PATH_MAXLINE + 20] = "";
	char ylabel[MB_PATH_MAXLINE + 20] = "";
	char zlabel[MB_PATH_MAXLINE + 20] = "";
	char title[MB_PATH_MAXLINE] = "";
	char nlabel[MB_PATH_MAXLINE] = "";
	char sdlabel[MB_PATH_MAXLINE] = "";

	/* other variables */
	FILE *dfp = NULL;
	FILE *rfp = NULL;
	int kgrid, kout, kint, ib, ix, iy;
	int ix1, ix2, iy1, iy2;

	double foot_dx, foot_dy, foot_dxn, foot_dyn;
	double foot_lateral, beam_altitude, foot_range, foot_theta;
	double foot_dtheta, foot_dphi;
	double foot_hwidth, foot_hlength;
	int foot_wix, foot_wiy, foot_lix, foot_liy, foot_dix, foot_diy;
	double sbath;
	double xx0, yy0, bdx, bdy, xx1, xx2, yy1, yy2;
	double prx[5], pry[5];
	int use_weight;

	int gxdim = 0;
	int gydim = 0;

	bool time_ok = true;
	bool region_ok = false;
	bool footprint_ok = false;

	/* if requested expand the grid bounds */
	if (boundsfactor > 1.0) {
		xx1 = 0.5 * (boundsfactor - 1.0) * (gbnd[1] - gbnd[0]);
		yy1 = 0.5 * (boundsfactor - 1.0) * (gbnd[3] - gbnd[2]);
		gbnd[0] -= xx1;
		gbnd[1] += xx1;
		gbnd[2] -= yy1;
		gbnd[3] += yy1;
	}

	/* if bounds not specified then quit */
	if (gbnd[0] >= gbnd[1] || gbnd[2] >= gbnd[3]) {
		fprintf(stderr, "\nGrid bounds not properly specified:\n\t%f %f %f %f\n", gbnd[0], gbnd[1], gbnd[2], gbnd[3]);
		fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
		Return(GMT_RUNTIME_ERROR);
	}

	/* footprint option only for bathymetry */
	if ((grid_mode == MBGRID_WEIGHTED_FOOTPRINT_SLOPE || grid_mode == MBGRID_WEIGHTED_FOOTPRINT) &&
		(datatype != MBGRID_DATA_TOPOGRAPHY && datatype != MBGRID_DATA_BATHYMETRY)) {
		grid_mode = MBGRID_WEIGHTED_MEAN;
	}

	/* CUBE option only for bathymetry */
	if (grid_mode == MBGRID_CUBE && datatype != MBGRID_DATA_TOPOGRAPHY && datatype != MBGRID_DATA_BATHYMETRY) {
		fprintf(stderr, "\nCUBE (-F9) grids bathymetry or topography only; using the Gaussian weighted mean\n");
		grid_mode = MBGRID_WEIGHTED_MEAN;
	}

	/* CUBE: the IHO S-44 limits of the selected edition and order (the sounding uncertainty
	   model and the TVU bound of the influence radius), and the checks of the options */
	if (grid_mode == MBGRID_CUBE) {
		char cube_message[MB_PATH_MAXLINE];
		int cube_error = MB_ERROR_NO_ERROR;
		bool cube_ok = mb_cube_resolve_options(verbose, cube, cube_message, sizeof(cube_message), &cube_error) == MB_SUCCESS;
		if (!cube_ok)
			fprintf(stderr, "%s", cube_message);
		if (cube_ok && mb_cube_check_options(verbose, THIS_MODULE_NAME, cube, cube_message, sizeof(cube_message), &cube_error) != MB_SUCCESS) {
			fprintf(stderr, "%s", cube_message);
			cube_ok = false;
		}
		if (!cube_ok) {
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			Return(GMT_RUNTIME_ERROR);
		}
	}

	/* more option not available with minimum or maximum filter algorithms */
	if (more && (grid_mode == MBGRID_MINIMUM_FILTER || grid_mode == MBGRID_MAXIMUM_FILTER))
		more = false;

	/* NaN cannot be used for ASCII grids */
	if (use_NaN && (gridkind == MBGRID_ASCII || gridkind == MBGRID_ARCASCII))
		use_NaN = false;

	/* define NaN in case it's needed */
	if (use_NaN) {
		outclipvalue = (float)NAN;
	}

	bool use_projection = false;
	bool use_datum = false; /* output in a geographic datum other than WGS84 */
	double meters_per_unit = 1.0;
	char projection_units[MB_NAME_LENGTH] = "meters";

	/* read the units of the grid spacing */
	if (set_spacing)
		mbgrid_spacing_units(units, sizeof(units), &dx_set, &dy_set);

	/* a geographic coordinate system given with -J: the grid is in longitude and
	   latitude as without -J, in the datum of that system if it is not WGS84 */
	if (projection_pars_f && strlen(projection_pars) > 3 && strncmp(projection_pars, "UTM", 3) != 0
			&& strncmp(projection_pars, "LTM", 3) != 0 && strncmp(projection_pars, "ltm", 3) != 0) {
		if (mb_proj_units(verbose, projection_pars, &meters_per_unit, projection_units, &error) == MB_SUCCESS
				&& meters_per_unit <= 0.0) {
			projection_pars_f = false;
			mb_path datum_id = "";
			if (mbgrid_datum_init(verbose, projection_pars, gbnd, &pjptr, datum_id, &error) != MB_SUCCESS) {
				fprintf(stderr, "\nNo transformation from WGS84 to the geographic coordinate system %s is available\n", projection_pars);
				fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
				mb_memory_clear(verbose, &memclear_error);
				Return(GMT_RUNTIME_ERROR);
			}
			use_datum = pjptr != NULL;
			if (use_datum) {
				snprintf(projection_id, sizeof(projection_id), "%s", datum_id);

				/* bounds taken from the data are in WGS84, those of -R in the output datum */
				if (bounds_from_data && mb_proj_datum_bounds(verbose, pjptr, true, gbnd, &error) != MB_SUCCESS) {
					fprintf(stderr, "\nThe data are not inside the area of use of the geographic coordinate system %s\n", projection_id);
					fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
			}
			else
				meters_per_unit = 1.0;
		}
		error = MB_ERROR_NO_ERROR;
	}

	/* deal with projected gridding */
	if (projection_pars_f) {

		/* check for UTM with undefined zone */
		if (strcmp(projection_pars, "UTM") == 0 || strcmp(projection_pars, "U") == 0 ||
			strcmp(projection_pars, "utm") == 0 || strcmp(projection_pars, "u") == 0) {
			double reference_lon = 0.5 * (gbnd[0] + gbnd[1]);
			if (reference_lon < 180.0) reference_lon += 360.0;
			if (reference_lon >= 180.0) reference_lon -= 360.0;
			const int utm_zone = (int)(((reference_lon + 183.0) / 6.0) + 0.5);
			double reference_lat = 0.5 * (gbnd[2] + gbnd[3]);
			if (reference_lat >= 0.0)
				snprintf(projection_id, sizeof(projection_id), "UTM%2.2dN", utm_zone);
			else
				snprintf(projection_id, sizeof(projection_id), "UTM%2.2dS", utm_zone);
		} else if (strncmp(projection_pars, "LTM", 3) == 0 || strncmp(projection_pars, "ltm", 3) == 0 ||
				   strcmp(projection_pars, "L") == 0 || strcmp(projection_pars, "l") == 0) {
			double reference_lon;
			double reference_lat;
			if (sscanf(projection_pars, "LTM%lf/%lf", &reference_lon, &reference_lat) == 2 ||
				sscanf(projection_pars, "ltm%lf/%lf", &reference_lon, &reference_lat) == 2) {
				snprintf(projection_id, sizeof(projection_id), "LTM%s", &projection_pars[3]);
			} else {
				reference_lon = 0.5 * (gbnd[0] + gbnd[1]);
				reference_lat = 0.5 * (gbnd[2] + gbnd[3]);
				snprintf(projection_id, sizeof(projection_id), "LTM%.5f/%.5f", reference_lon, reference_lat);
			}
		} else
			strcpy(projection_id, projection_pars);

		use_projection = true;
		const int proj_status = mb_proj_init(verbose, projection_id, &pjptr, &error);

		if (proj_status != MB_SUCCESS) {
			fprintf(stderr, "\nOutput projection %s not found in database\n", projection_id);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		/* get the units of the projection: all calculations are done with eastings
		   and northings in meters, and the output grids are in the units of the
		   projection */
		if (mb_proj_units(verbose, projection_id, &meters_per_unit, projection_units, &error) != MB_SUCCESS) {
			fprintf(stderr, "\nOutput projection %s is not a projected coordinate system with units of length\n", projection_id);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		/* translate lon lat bounds from UTM if required */
		if (gbnd[0] < -360.0 || gbnd[0] > 360.0 || gbnd[1] < -360.0 || gbnd[1] > 360.0 ||
			gbnd[2] < -90.0 || gbnd[2] > 90.0 || gbnd[3] < -90.0 || gbnd[3] > 90.0) {
			/* bounds given as eastings and northings are in the units of the projection */
			for (int i = 0; i < 4; i++)
				gbnd[i] *= meters_per_unit;

			xx = gbnd[0]; yy = gbnd[2];
			mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
			mb_apply_lonflip(verbose, lonflip, &xlon);
			obnd[0] = xlon; obnd[1] = xlon; obnd[2] = ylat; obnd[3] = ylat;
			xx = gbnd[1]; yy = gbnd[2];
			mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
			mb_apply_lonflip(verbose, lonflip, &xlon);
			obnd[0] = MIN(obnd[0], xlon); obnd[1] = MAX(obnd[1], xlon);
			obnd[2] = MIN(obnd[2], ylat); obnd[3] = MAX(obnd[3], ylat);
			xx = gbnd[0]; yy = gbnd[3];
			mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
			mb_apply_lonflip(verbose, lonflip, &xlon);
			obnd[0] = MIN(obnd[0], xlon); obnd[1] = MAX(obnd[1], xlon);
			obnd[2] = MIN(obnd[2], ylat); obnd[3] = MAX(obnd[3], ylat);
			xx = gbnd[1]; yy = gbnd[3];
			mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
			mb_apply_lonflip(verbose, lonflip, &xlon);
			obnd[0] = MIN(obnd[0], xlon); obnd[1] = MAX(obnd[1], xlon);
			obnd[2] = MIN(obnd[2], ylat); obnd[3] = MAX(obnd[3], ylat);
		} else {
			obnd[0] = gbnd[0]; obnd[1] = gbnd[1]; obnd[2] = gbnd[2]; obnd[3] = gbnd[3];
			xlon = obnd[0]; ylat = obnd[2];
			mbgrid_proj_forward(verbose, pjptr, meters_per_unit, xlon, ylat, &xx, &yy, &error);
			gbnd[0] = xx; gbnd[1] = xx; gbnd[2] = yy; gbnd[3] = yy;
			xlon = obnd[1]; ylat = obnd[2];
			mbgrid_proj_forward(verbose, pjptr, meters_per_unit, xlon, ylat, &xx, &yy, &error);
			gbnd[0] = MIN(gbnd[0], xx); gbnd[1] = MAX(gbnd[1], xx);
			gbnd[2] = MIN(gbnd[2], yy); gbnd[3] = MAX(gbnd[3], yy);
			xlon = obnd[0]; ylat = obnd[3];
			mbgrid_proj_forward(verbose, pjptr, meters_per_unit, xlon, ylat, &xx, &yy, &error);
			gbnd[0] = MIN(gbnd[0], xx); gbnd[1] = MAX(gbnd[1], xx);
			gbnd[2] = MIN(gbnd[2], yy); gbnd[3] = MAX(gbnd[3], yy);
			xlon = obnd[1]; ylat = obnd[3];
			mbgrid_proj_forward(verbose, pjptr, meters_per_unit, xlon, ylat, &xx, &yy, &error);
			gbnd[0] = MIN(gbnd[0], xx); gbnd[1] = MAX(gbnd[1], xx);
			gbnd[2] = MIN(gbnd[2], yy); gbnd[3] = MAX(gbnd[3], yy);
		}

		mbgrid_missing_files(verbose, projection_id, pjptr, obnd);

		mb_coor_scale(verbose, 0.5 * (obnd[2] + obnd[3]), &mtodeglon, &mtodeglat);
		deglontokm = 0.001 / mtodeglon;
		deglattokm = 0.001 / mtodeglat;
		if (shift_mode != MBGRID_SHIFT_NONE) {
			shift_lon = shift_x * mtodeglon;
			shift_lat = shift_y * mtodeglat;
		}

		/* calculate grid properties: projected coordinates are used in meters, so the
		   spacing is converted to meters, angles with the lengths of a degree of
		   longitude and of latitude at the central latitude of the grid */
		if (set_spacing) {
			if (strcmp(units, "km") == 0) {
				dx_set = 1000.0 * dx_set;
				dy_set = 1000.0 * dy_set;
			}
			else if (strcmp(units, "feet") == 0) {
				/* the foot of a projection in feet (e.g. the US survey foot), or
				   else the international foot */
				const double foot = meters_per_unit > 0.304 && meters_per_unit < 0.306 ? meters_per_unit : 0.3048;
				dx_set = foot * dx_set;
				dy_set = foot * dy_set;
			}
			else if (strcmp(units, "meters") != 0) {
				if (strcmp(units, "arcmin") == 0) {
					dx_set = dx_set / 60.0;
					dy_set = dy_set / 60.0;
				}
				else if (strcmp(units, "arcsec") == 0) {
					dx_set = dx_set / 3600.0;
					dy_set = dy_set / 3600.0;
				}
				dx_set = dx_set / mtodeglon;
				dy_set = dy_set / mtodeglat;
			}
			strcpy(units, "meters");
			xdim = (int)lrint((gbnd[1] - gbnd[0]) / dx_set + 1);
			if (dy_set <= 0.0) dy_set = dx_set;
			ydim = (int)lrint((gbnd[3] - gbnd[2]) / dy_set + 1);
			if (spacing_priority) {
				gbnd[1] = gbnd[0] + dx_set * (xdim - 1);
				gbnd[3] = gbnd[2] + dy_set * (ydim - 1);
			}
		}
	} else {
		mb_coor_scale(verbose, 0.5 * (gbnd[2] + gbnd[3]), &mtodeglon, &mtodeglat);
		deglontokm = 0.001 / mtodeglon;
		deglattokm = 0.001 / mtodeglat;
		if (shift_mode != MBGRID_SHIFT_NONE) {
			shift_lon = shift_x * mtodeglon;
			shift_lat = shift_y * mtodeglat;
		}

		if (set_spacing && (units[0] == 'M' || units[0] == 'm')) {
			xdim = (int)lrint((gbnd[1] - gbnd[0]) / (mtodeglon * dx_set) + 1);
			if (dy_set <= 0.0) dy_set = mtodeglon * dx_set / mtodeglat;
			ydim = (int)lrint((gbnd[3] - gbnd[2]) / (mtodeglat * dy_set) + 1);
			if (spacing_priority) {
				gbnd[1] = gbnd[0] + mtodeglon * dx_set * (xdim - 1);
				gbnd[3] = gbnd[2] + mtodeglat * dy_set * (ydim - 1);
			}
			strcpy(units, "meters");
		} else if (set_spacing && (units[0] == 'K' || units[0] == 'k')) {
			xdim = (int)lrint((gbnd[1] - gbnd[0]) * deglontokm / dx_set + 1);
			if (dy_set <= 0.0) dy_set = deglattokm * dx_set / deglontokm;
			ydim = (int)lrint((gbnd[3] - gbnd[2]) * deglattokm / dy_set + 1);
			if (spacing_priority) {
				gbnd[1] = gbnd[0] + dx_set * (xdim - 1) / deglontokm;
				gbnd[3] = gbnd[2] + dy_set * (ydim - 1) / deglattokm;
			}
			strcpy(units, "km");
		} else if (set_spacing && (units[0] == 'F' || units[0] == 'f')) {
			xdim = (int)lrint((gbnd[1] - gbnd[0]) / (mtodeglon * 0.3048 * dx_set) + 1);
			if (dy_set <= 0.0) dy_set = mtodeglon * dx_set / mtodeglat;
			ydim = (int)lrint((gbnd[3] - gbnd[2]) / (mtodeglat * 0.3048 * dy_set) + 1);
			if (spacing_priority) {
				gbnd[1] = gbnd[0] + mtodeglon * 0.3048 * dx_set * (xdim - 1);
				gbnd[3] = gbnd[2] + mtodeglat * 0.3048 * dy_set * (ydim - 1);
			}
			strcpy(units, "feet");
		} else if (set_spacing) {
			if (strncmp(units, "arcmin", 6) == 0) { dx_set /= 60.0; dy_set /= 60.0; strcpy(units, "degrees"); }
			else if (strncmp(units, "arcsec", 6) == 0) { dx_set /= 3600.0; dy_set /= 3600.0; strcpy(units, "degrees"); }
			else strcpy(units, "degrees");
			xdim = (int)lrint((gbnd[1] - gbnd[0]) / dx_set + 1);
			if (dy_set <= 0.0) dy_set = dx_set;
			ydim = (int)lrint((gbnd[3] - gbnd[2]) / dy_set + 1);
			if (spacing_priority) {
				gbnd[1] = gbnd[0] + dx_set * (xdim - 1);
				gbnd[3] = gbnd[2] + dy_set * (ydim - 1);
			}
		}
	}

	/* calculate other grid properties */
	dx = (gbnd[1] - gbnd[0]) / (xdim - 1);
	dy = (gbnd[3] - gbnd[2]) / (ydim - 1);
	factor = 4.0 / (scale * scale * dx * dy);
	offx = 0; offy = 0;
	if (extend > 0.0) { offx = (int)(extend * xdim); offy = (int)(extend * ydim); }
	xtradim = (int)scale + 2;
	gxdim = xdim + 2 * offx;
	gydim = ydim + 2 * offy;
	wbnd[0] = gbnd[0] - offx * dx;
	wbnd[1] = gbnd[1] + offx * dx;
	wbnd[2] = gbnd[2] - offy * dy;
	wbnd[3] = gbnd[3] + offy * dy;
	if (datatype == MBGRID_DATA_TOPOGRAPHY) topofactor = -1.0; else topofactor = 1.0;
	if (bathy_in_feet && (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY))
		topofactor /= 0.3048;

	if (gridkind == MBGRID_ARCASCII && fabs(dx - dy) > MBGRID_TINY) {
		fprintf(stderr, "\nArc Ascii grid output (-G4) requires square cells, but grid intervals dx:%f dy:%f differ...\n", dx, dy);
		fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
		Return(GMT_RUNTIME_ERROR);
	}

	/* check the grid dimensions: at least two cells in each direction, and no more
	   cells in the working grid than an int index can address */
	if (xdim < 2 || ydim < 2 || (double)gxdim * (double)gydim > (double)INT_MAX) {
		fprintf(stderr, "\nGrid dimensions not usable: %d x %d (working grid %d x %d)\n", xdim, ydim, gxdim, gydim);
		fprintf(stderr, "A grid needs at least 2 x 2 cells and at most %d cells\n", INT_MAX);
		if (set_spacing)
			fprintf(stderr, "Grid spacing: %g/%g %s (-E values without units are in meters)\n", dx_set, dy_set, units);
		fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
		Return(GMT_RUNTIME_ERROR);
	}

	/* with a background (-K) the background points are held in arrays first
	   allocated for twice as many points as working grid cells, which must not
	   be more points than the spline interpolation takes */
	if (grdrasterid != 0 && (double)gxdim * (double)gydim > (double)(MBGRID_ZGRID_POINTS_MAX / 2)) {
		fprintf(stderr, "\nGrid dimensions too large for a background (-K): %d x %d (working grid %d x %d)\n", xdim, ydim,
						gxdim, gydim);
		fprintf(stderr, "With -K a grid can have at most %d cells; use larger cells or leave out -K\n",
						MBGRID_ZGRID_POINTS_MAX / 2);
		fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
		Return(GMT_RUNTIME_ERROR);
	}

	/* CUBE works in metres: node spacing, and the memory the grid needs */
	if (grid_mode == MBGRID_CUBE) {
		int cube_error = MB_ERROR_NO_ERROR;
		if (use_projection) {
			cube_dx = dx;
			cube_dy = dy;
		}
		else {
			cube_dx = dx / mtodeglon;
			cube_dy = dy / mtodeglat;

			/* CUBE distances use the longitude scale of the grid center */
			double mtodeglon_south, mtodeglon_north, mtodeglat_tmp;
			mb_coor_scale(verbose, wbnd[2], &mtodeglon_south, &mtodeglat_tmp);
			mb_coor_scale(verbose, wbnd[3], &mtodeglon_north, &mtodeglat_tmp);
			if (fabs(mtodeglon_south - mtodeglon) > 0.01 * mtodeglon || fabs(mtodeglon_north - mtodeglon) > 0.01 * mtodeglon)
				fprintf(stderr, "\nWarning: CUBE distances in this geographic grid are in error by more than 1%%\n"
				                "at its northern or southern edge; a projected grid (-J) is recommended\n");
		}
		mb_cube_estimate_memory(verbose, &cube->param, gxdim, gydim, &cube_memory, &cube_error);
		if (cube_memory > cube->memory_limit * 1.0e9) {
			fprintf(stderr, "\nThe CUBE grid of %d x %d nodes may need %.1f GB of memory, more than the limit of %.1f GB\n",
			        gxdim, gydim, cube_memory / 1.0e9, cube->memory_limit);
			fprintf(stderr, "set by --cube-memory-limit; use a larger grid spacing or a smaller area\n");
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			Return(GMT_RUNTIME_ERROR);
		}
	}

	/* get data input bounds in lon lat */
	if (!use_projection) {
		bounds[0] = wbnd[0]; bounds[1] = wbnd[1]; bounds[2] = wbnd[2]; bounds[3] = wbnd[3];
		/* the data are selected in WGS84 */
		if (use_datum && mb_proj_datum_bounds(verbose, pjptr, false, bounds, &error) != MB_SUCCESS) {
			fprintf(stderr, "\nThe grid is not inside the area of use of the geographic coordinate system %s\n", projection_id);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
	} else {
		xx = wbnd[0] - 0.05 * (wbnd[1] - wbnd[0]); yy = wbnd[2] - 0.05 * (wbnd[3] - wbnd[2]);
		mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
		mb_apply_lonflip(verbose, lonflip, &xlon);
		bounds[0] = xlon; bounds[1] = xlon; bounds[2] = ylat; bounds[3] = ylat;
		xx = wbnd[1] + 0.05 * (wbnd[1] - wbnd[0]); yy = wbnd[2] - 0.05 * (wbnd[3] - wbnd[2]);
		mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
		mb_apply_lonflip(verbose, lonflip, &xlon);
		bounds[0] = MIN(bounds[0], xlon); bounds[1] = MAX(bounds[1], xlon);
		bounds[2] = MIN(bounds[2], ylat); bounds[3] = MAX(bounds[3], ylat);
		xx = wbnd[0] - 0.05 * (wbnd[1] - wbnd[0]); yy = wbnd[3] + 0.05 * (wbnd[3] - wbnd[2]);
		mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
		mb_apply_lonflip(verbose, lonflip, &xlon);
		bounds[0] = MIN(bounds[0], xlon); bounds[1] = MAX(bounds[1], xlon);
		bounds[2] = MIN(bounds[2], ylat); bounds[3] = MAX(bounds[3], ylat);
		xx = wbnd[1] + 0.05 * (wbnd[1] - wbnd[0]); yy = wbnd[3] + 0.05 * (wbnd[3] - wbnd[2]);
		mbgrid_proj_inverse(verbose, pjptr, meters_per_unit, xx, yy, &xlon, &ylat, &error);
		mb_apply_lonflip(verbose, lonflip, &xlon);
		bounds[0] = MIN(bounds[0], xlon); bounds[1] = MAX(bounds[1], xlon);
		bounds[2] = MIN(bounds[2], ylat); bounds[3] = MAX(bounds[3], ylat);
	}

	/* extend the bounds slightly */
	xx = MIN(0.05 * (bounds[1] - bounds[0]), 0.1);
	yy = MIN(0.05 * (bounds[3] - bounds[2]), 0.1);
	bounds[0] -= xx; bounds[1] += xx; bounds[2] -= yy; bounds[3] += yy;

	/* figure out lonflip for data bounds */
	if (bounds[0] < -180.0) lonflip = -1;
	else if (bounds[1] > 180.0) lonflip = 1;
	else if (lonflip == -1 && bounds[1] > 0.0) lonflip = 0;
	else if (lonflip == 1 && bounds[0] < 0.0) lonflip = 0;

	/* check interpolation parameters */
	if ((clipmode == MBGRID_INTERP_GAP || clipmode == MBGRID_INTERP_NEAR) && clip > xdim && clip > ydim)
		clipmode = MBGRID_INTERP_ALL;
	if (clipmode == MBGRID_INTERP_ALL)
		clip = MAX(xdim, ydim);

	bdata_origin_x = 0.5 * (wbnd[0] + wbnd[1]);
	bdata_origin_y = 0.5 * (wbnd[2] + wbnd[3]);

	/* set plot label strings */
	if (use_projection) {
		snprintf(xlabel, sizeof(xlabel), "Easting (%s)", projection_units);
		snprintf(ylabel, sizeof(ylabel), "Northing (%s)", projection_units);
	} else {
		strcpy(xlabel, "Longitude");
		strcpy(ylabel, "Latitude");
	}
	if (datatype == MBGRID_DATA_BATHYMETRY) {
		strcpy(zlabel, bathy_in_feet ? "Depth (ft)" : "Depth (m)");
		strcpy(nlabel, "Number of Depth Data Points");
		strcpy(sdlabel, bathy_in_feet ? "Depth Standard Deviation (ft)" : "Depth Standard Deviation (m)");
		strcpy(title, "Bathymetry Grid");
	} else if (datatype == MBGRID_DATA_TOPOGRAPHY) {
		strcpy(zlabel, bathy_in_feet ? "Topography (ft)" : "Topography (m)");
		strcpy(nlabel, "Number of Topography Data Points");
		strcpy(sdlabel, bathy_in_feet ? "Topography Standard Deviation (ft)" : "Topography Standard Deviation (m)");
		strcpy(title, "Topography Grid");
	} else if (datatype == MBGRID_DATA_AMPLITUDE) {
		strcpy(zlabel, "Amplitude");
		strcpy(nlabel, "Number of Amplitude Data Points");
		strcpy(sdlabel, "Amplitude Standard Deviation (m)");
		strcpy(title, "Amplitude Grid");
	} else if (datatype == MBGRID_DATA_SIDESCAN) {
		strcpy(zlabel, "Sidescan");
		strcpy(nlabel, "Number of Sidescan Data Points");
		strcpy(sdlabel, "Sidescan Standard Deviation (m)");
		strcpy(title, "Sidescan Grid");
	}

	/* CUBE: the sigma grid holds CUBE's uncertainty scaled by --cube-uncertainty-scale (1.96,
	   95%), and the count grid the soundings in the reported hypothesis */
	if (grid_mode == MBGRID_CUBE) {
		const char *unit = bathy_in_feet ? "ft" : "m";
		const char *quantity = (datatype == MBGRID_DATA_TOPOGRAPHY) ? "Topography" : "Depth";
		if (cube->model == MB_CUBE_MODEL_IHO && !cube_uncertainty_set) {
			char base_title[MB_PATH_MAXLINE];
			snprintf(base_title, sizeof(base_title), "%s", title);
			snprintf(title, sizeof(title), "%s, CUBE %s", base_title, cube->iho_label);
		}
		snprintf(nlabel, sizeof(nlabel), "Number of %s Data Points in CUBE Hypothesis", quantity);
		if (fabs(cube->param.sd2conf - 1.96) < MBGRID_TINY)
			snprintf(sdlabel, sizeof(sdlabel), "%s CUBE Uncertainty, 95%% (%s)", quantity, unit);
		else
			snprintf(sdlabel, sizeof(sdlabel), "%s CUBE Uncertainty, %g Sigma (%s)", quantity, cube->param.sd2conf, unit);
	}

	/* output info */
	if (verbose >= 0) {
		fprintf(stderr, "\nMBGRID Parameters:\n");
		fprintf(stderr, "List of input files: %s\n", filelist);
		fprintf(stderr, "Output fileroot:     %s\n", fileroot);
		fprintf(stderr, "Input Data Type:     ");
		if (datatype == MBGRID_DATA_BATHYMETRY) {
			fprintf(stderr, "Bathymetry\n");
			if (bathy_in_feet) fprintf(stderr, "Bathymetry gridded in feet\n");
		} else if (datatype == MBGRID_DATA_TOPOGRAPHY) {
			fprintf(stderr, "Topography\n");
			if (bathy_in_feet) fprintf(stderr, "Topography gridded in feet\n");
		} else if (datatype == MBGRID_DATA_AMPLITUDE) fprintf(stderr, "Amplitude\n");
		else if (datatype == MBGRID_DATA_SIDESCAN) fprintf(stderr, "Sidescan\n");
		else fprintf(stderr, "Unknown?\n");
		fprintf(stderr, "Gridding algorithm:  ");
		if (grid_mode == MBGRID_MEDIAN_FILTER) fprintf(stderr, "Median Filter\n");
		else if (grid_mode == MBGRID_MINIMUM_FILTER) fprintf(stderr, "Minimum Filter\n");
		else if (grid_mode == MBGRID_MAXIMUM_FILTER) fprintf(stderr, "Maximum Filter\n");
		else if (grid_mode == MBGRID_WEIGHTED_FOOTPRINT_SLOPE) fprintf(stderr, "Footprint-Slope Weighted Mean\n");
		else if (grid_mode == MBGRID_WEIGHTED_FOOTPRINT) fprintf(stderr, "Footprint Weighted Mean\n");
		else if (grid_mode == MBGRID_MINIMUM_WEIGHTED_MEAN) fprintf(stderr, "Minimum Gaussian Weighted Mean\n");
		else if (grid_mode == MBGRID_MAXIMUM_WEIGHTED_MEAN) fprintf(stderr, "Maximum Gaussian Weighted Mean\n");
		else if (grid_mode == MBGRID_CUBE) fprintf(stderr, "CUBE (Combined Uncertainty and Bathymetry Estimator)\n");
		else fprintf(stderr, "Gaussian Weighted Mean\n");
		fprintf(stderr, "Grid projection: %s\n", projection_id);
		if (use_projection) {
			fprintf(stderr, "Projection ID: %s\n", projection_id);
			if (meters_per_unit != 1.0)
				fprintf(stderr, "Projection units: %s (%.12g m)\n", projection_units, meters_per_unit);
		}
		fprintf(stderr, "Grid dimensions: %d %d\n", xdim, ydim);
		fprintf(stderr, "Grid bounds:\n");
		if (use_projection) {
			fprintf(stderr, "  Eastings:  %9.4f %9.4f\n", gbnd[0] / meters_per_unit, gbnd[1] / meters_per_unit);
			fprintf(stderr, "  Northings: %9.4f %9.4f\n", gbnd[2] / meters_per_unit, gbnd[3] / meters_per_unit);
			fprintf(stderr, "  Longitude: %9.4f %9.4f\n", obnd[0], obnd[1]);
			fprintf(stderr, "  Latitude:  %9.4f %9.4f\n", obnd[2], obnd[3]);
		} else {
			fprintf(stderr, "  Longitude: %9.4f %9.4f\n", gbnd[0], gbnd[1]);
			fprintf(stderr, "  Latitude:  %9.4f %9.4f\n", gbnd[2], gbnd[3]);
		}
		if (boundsfactor > 1.0)
			fprintf(stderr, "  Grid bounds correspond to %f times actual data coverage\n", boundsfactor);
		fprintf(stderr, "Working grid dimensions: %d %d\n", gxdim, gydim);
		if (use_projection) {
			fprintf(stderr, "Working Grid bounds:\n");
			fprintf(stderr, "  Eastings:  %9.4f %9.4f\n", wbnd[0] / meters_per_unit, wbnd[1] / meters_per_unit);
			fprintf(stderr, "  Northings: %9.4f %9.4f\n", wbnd[2] / meters_per_unit, wbnd[3] / meters_per_unit);
			fprintf(stderr, "Easting interval:  %f meters\n", dx);
			fprintf(stderr, "Northing interval: %f meters\n", dy);
			if (meters_per_unit != 1.0) {
				fprintf(stderr, "Output Easting interval:  %f %s\n", dx / meters_per_unit, projection_units);
				fprintf(stderr, "Output Northing interval: %f %s\n", dy / meters_per_unit, projection_units);
			}
			if (set_spacing) {
				fprintf(stderr, "Specified Easting interval:  %f %s\n", dx_set, units);
				fprintf(stderr, "Specified Northing interval: %f %s\n", dy_set, units);
			}
		} else {
			fprintf(stderr, "Working Grid bounds:\n");
			fprintf(stderr, "  Longitude: %9.4f %9.4f\n", wbnd[0], wbnd[1]);
			fprintf(stderr, "  Latitude:  %9.4f %9.4f\n", wbnd[2], wbnd[3]);
			fprintf(stderr, "Longitude interval: %f degrees or %f m\n", dx, 1000 * dx * deglontokm);
			fprintf(stderr, "Latitude interval:  %f degrees or %f m\n", dy, 1000 * dy * deglattokm);
			if (set_spacing) {
				fprintf(stderr, "Specified Longitude interval: %f %s\n", dx_set, units);
				fprintf(stderr, "Specified Latitude interval:  %f %s\n", dy_set, units);
			}
		}
		if (shift_mode == MBGRID_SHIFT_BOUNDS && use_projection) {
			fprintf(stderr, "Grid shift (applied to the bounds of output grids):\n");
			fprintf(stderr, "  East shift:   %9.4f m\n", shift_x);
			fprintf(stderr, "  North shift:  %9.4f m\n", shift_y);
		} else if (shift_mode == MBGRID_SHIFT_BOUNDS) {
			fprintf(stderr, "Grid shift (applied to the bounds of output grids):\n");
			fprintf(stderr, "  Longitude interval: %g degrees or %f m\n", shift_lon, shift_x);
			fprintf(stderr, "  Latitude interval:  %g degrees or %f m\n", shift_lat, shift_y);
		} else if (shift_mode == MBGRID_SHIFT_DATA) {
			fprintf(stderr, "Data shift (applied to the position of input data):\n");
			fprintf(stderr, "  Longitude interval: %g degrees or %f m\n", shift_lon, shift_x);
			fprintf(stderr, "  Latitude interval:  %g degrees or %f m\n", shift_lat, shift_y);
		}
		fprintf(stderr, "Input data bounds:\n");
		fprintf(stderr, "  Longitude: %9.4f %9.4f\n", bounds[0], bounds[1]);
		fprintf(stderr, "  Latitude:  %9.4f %9.4f\n", bounds[2], bounds[3]);
		if (grid_mode == MBGRID_WEIGHTED_MEAN)
			fprintf(stderr, "Gaussian filter 1/e length: %f grid intervals\n", scale);
		if (grid_mode == MBGRID_WEIGHTED_FOOTPRINT_SLOPE || grid_mode == MBGRID_WEIGHTED_FOOTPRINT)
			fprintf(stderr, "Footprint 1/e distance: %f times footprint\n", scale);
		if (grid_mode == MBGRID_MINIMUM_WEIGHTED_MEAN)
			fprintf(stderr, "Minimum filter threshold for Minimum Weighted Mean: %f\n", minormax_weighted_mean_threshold);
		if (grid_mode == MBGRID_CUBE) {
			const char *extractor_name[] = {"prior, most soundings", "likelihood, nearby single hypothesis",
			                                "posterior, likelihood and number of soundings",
			                                "predicted, closest to the predicted surface"};
			const char *uncertainty_name[] = {"sample variance", "posterior variance", "larger of sample and posterior variance"};
			fprintf(stderr, "CUBE parameters:\n");
			if (cube_uncertainty_set)
				fprintf(stderr, "  Sounding uncertainty:   TVU sqrt(%g^2 + (%g * depth)^2) m, THU %g + %g * depth m, at 95%%\n",
				        cube_tvu_a, cube_tvu_b, cube_thu_a, cube_thu_b);
			else if (cube->model == MB_CUBE_MODEL_IHO)
				fprintf(stderr, "  Sounding uncertainty:   %s, TVU a %.3f m, b %.4f; THU %.1f m + %.0f%% of depth\n",
				        cube->iho_label, cube->param.tvu_a, cube->param.tvu_b, cube->thu_fixed, 100.0 * cube->thu_fraction);
			else if (cube->model == MB_CUBE_MODEL_CONSTANT)
				fprintf(stderr, "  Sounding uncertainty:   constant, vertical sigma %f m, horizontal sigma %f m\n", cube->sigma_v,
				        cube->sigma_h);
			else
				fprintf(stderr, "  Sounding uncertainty:   vertical sigma sqrt(%f^2 + (%f * depth)^2) m,\n"
				                "                          horizontal sigma sqrt(%f^2 + (%f * depth)^2) m\n",
				        cube->model_a, cube->model_b, cube->sigma_h, cube->model_c);
			fprintf(stderr, "  Influence radius limit: %s TVU, %.2f horizontal sigma\n", cube->iho_label,
			        cube->param.influence_scale);
			fprintf(stderr, "  Depth used in models:   %s\n",
			        cube->depth_below_sonar ? "depth below the sonar" : "depth below the sea surface");
			fprintf(stderr, "  Capture distance:       max(%.3f * depth, %.3f m)\n", cube->param.capture_scale, cube->param.capture_min);
			fprintf(stderr, "  Node spacing:           %f m x %f m\n", cube_dx, cube_dy);
			fprintf(stderr, "  Median queue length:    %d\n", cube->param.median_length);
			fprintf(stderr, "  Hypothesis selection:   %s\n", extractor_name[cube->param.extractor]);
			if (cube->param.extractor == MB_CUBE_EXTRACT_LIKELIHOOD || cube->param.extractor == MB_CUBE_EXTRACT_POSTERIOR) {
				int context_min = 0;
				int context_max = 0;
				int context_error = MB_ERROR_NO_ERROR;
				mb_cube_context_nodes(verbose, &cube->param, cube_dx, cube_dy, &context_min, &context_max, &context_error);
				fprintf(stderr, "  Guide search:           %.1f to %.1f m, %d to %d nodes\n", cube->param.min_context,
				        cube->param.max_context, context_min, context_max);
				if (context_max < 1) {
					const double spacing = MIN(cube_dx, cube_dy);
					fprintf(stderr, "  Warning: --cube-context=%g/%g is shorter than the node spacing, %.1f m; no neighbouring\n"
					                "           node is searched and the selection falls back to the prior rule.\n"
					                "           For this grid try --cube-context=%g/%g, 1 to 5 nodes.\n",
					        cube->param.min_context, cube->param.max_context, spacing, spacing, 5.0 * spacing);
				}
			}
			if (cube->prediction != MB_CUBE_PREDICTION_NONE) {
				if (cube->prediction == MB_CUBE_PREDICTION_MEDIAN)
					fprintf(stderr, "  Predicted surface:      median of the soundings nearest to each node of a grid with\n"
					                "                          %d times the node spacing, interpolated to the nodes\n",
					        cube->prediction_factor);
				else
					fprintf(stderr, "  Predicted surface:      grid %s\n", cube->prediction_file);
				fprintf(stderr, "  Predicted uncertainty:  %.2f%% of depth %s, 95%%; initial hypotheses %s\n", cube->prediction_pct,
				        cube->depth_below_sonar ? "below the sonar" : "below the sea surface", cube->prediction_hypotheses ? "on" : "off");
				if (cube->param.blunder)
					fprintf(stderr, "  Blunder test:           deeper than predicted by max(%.1f m, %.2f * depth, %.1f sigma)\n",
					        cube->param.blunder_min, cube->param.blunder_fraction, cube->param.blunder_scalar);
				else
					fprintf(stderr, "  Blunder test:           off\n");
			}
			fprintf(stderr, "  Reported uncertainty:   %.3f x sigma from the %s\n", cube->param.sd2conf,
			        uncertainty_name[cube->param.uncertainty_mode]);
			fprintf(stderr, "  Memory estimate:        %.2f GB, limit %.2f GB\n", cube_memory / 1.0e9, cube->memory_limit);
			fprintf(stderr, "  Datalist weights are not used by CUBE\n");
		}
		if (check_time && !first_in_stays) fprintf(stderr, "Swath overlap handling:       Last data used\n");
		if (check_time && first_in_stays) fprintf(stderr, "Swath overlap handling:       First data used\n");
		if (check_time) fprintf(stderr, "Swath overlap time threshold: %f minutes\n", timediff / 60.);
		if (clipmode == MBGRID_INTERP_NONE) fprintf(stderr, "Spline interpolation not applied\n");
		else if (clipmode == MBGRID_INTERP_GAP) {
			fprintf(stderr, "Spline interpolation applied to fill data gaps\n");
			fprintf(stderr, "Spline interpolation clipping dimension: %d\n", clip);
			fprintf(stderr, "Spline tension (range 0.0 to infinity): %f\n", tension);
		} else if (clipmode == MBGRID_INTERP_NEAR) {
			fprintf(stderr, "Spline interpolation applied near data\n");
			fprintf(stderr, "Spline interpolation clipping dimension: %d\n", clip);
			fprintf(stderr, "Spline tension (range 0.0 to infinity): %f\n", tension);
		} else if (clipmode == MBGRID_INTERP_ALL) {
			fprintf(stderr, "Spline interpolation applied to fill entire grid\n");
			fprintf(stderr, "Spline tension (range 0.0 to infinity): %f\n", tension);
		}
		if (grdrasterid == 0) fprintf(stderr, "Background not applied\n");
		else if (grdrasterid < 0) fprintf(stderr, "Background obtained using grd2xyz from GMT grid file: %s\n", backgroundfile);
		else fprintf(stderr, "Background obtained using grdraster from dataset: %d\n", grdrasterid);
		if (gridkind == MBGRID_ASCII) fprintf(stderr, "Grid format %d:  ascii table\n", gridkind);
		else if (gridkind == MBGRID_CDFGRD) fprintf(stderr, "Grid format %d:  GMT version 2 grd (netCDF)\n", gridkind);
		else if (gridkind == MBGRID_OLDGRD) fprintf(stderr, "Grid format %d:  GMT version 1 grd (binary)\n", gridkind);
		else if (gridkind == MBGRID_ARCASCII) fprintf(stderr, "Grid format %d:  Arc/Info ascii table\n", gridkind);
		else if (gridkind == MBGRID_GMTGRD) {
			fprintf(stderr, "Grid format %d:  GMT grid\n", gridkind);
			if (strlen(gridkindstring) > 0) fprintf(stderr, "GMT Grid ID:     %s\n", gridkindstring);
		}
		if (use_NaN) fprintf(stderr, "NaN values used to flag regions with no data\n");
		else fprintf(stderr, "Real value of %f used to flag regions with no data\n", outclipvalue);
		if (more) fprintf(stderr, "Data density and sigma grids also created\n");
		fprintf(stderr, "MBIO parameters:\n");
		fprintf(stderr, "  Ping averaging:       %d\n", pings);
		fprintf(stderr, "  Longitude flipping:   %d\n", lonflip);
		fprintf(stderr, "  Speed minimum:      %4.1f km/hr\n", speedmin);
	}
	if (verbose > 0) fprintf(stderr, "\n");

	/* if grdrasterid set extract background data
	    and interpolate it later onto internal grid */
	if (grdrasterid != 0) {
		if (grdrasterid > 0)
			fprintf(stderr, "\nExtracting background from grdraster dataset %d...\n", grdrasterid);
		else
			fprintf(stderr, "\nExtracting background from grid file %s...\n", backgroundfile);

		/* guess about twice the data actually expected */
		int nbackground_alloc = 2 * gxdim * gydim;

/* allocate and initialize background data arrays */
#ifdef USESURFACE
		status = mb_mallocd(verbose, __FILE__, __LINE__, nbackground_alloc * sizeof(float), (void **)&bxdata, &error);
		if (status == MB_SUCCESS)
			status = mb_mallocd(verbose, __FILE__, __LINE__, nbackground_alloc * sizeof(float), (void **)&bydata, &error);
		if (status == MB_SUCCESS)
			status = mb_mallocd(verbose, __FILE__, __LINE__, nbackground_alloc * sizeof(float), (void **)&bzdata, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating background data array:\n%s\n", message);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)bxdata, 0, nbackground_alloc * sizeof(float));
		memset((char *)bydata, 0, nbackground_alloc * sizeof(float));
		memset((char *)bzdata, 0, nbackground_alloc * sizeof(float));
#else
		status = mb_mallocd(verbose, __FILE__, __LINE__, 3 * nbackground_alloc * sizeof(float), (void **)&bdata, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating background interpolation work arrays:\n%s\n", message);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)bdata, 0, 3 * nbackground_alloc * sizeof(float));
#endif

		const int pid = (int)time(NULL);

		/* get initial grid using grdraster */
		if (grdrasterid > 0) {
			snprintf(backgroundfile, sizeof(backgroundfile), "tmpgrdraster%d.grd", pid);
			snprintf(plot_cmd, sizeof(plot_cmd), "grdraster %d -R%f/%f/%f/%f -G%s", grdrasterid, bounds[0], bounds[1], bounds[2], bounds[3],
							backgroundfile);
			fprintf(stderr, "Executing: %s\n", plot_cmd);
			const int fork_status = system(plot_cmd);
			if (fork_status != 0) {
				fprintf(stderr, "\nExecution of command:\n\t%s\nby system() call failed....\nProgram <%s> Terminated\n", plot_cmd,
								THIS_MODULE_NAME);
				mb_memory_clear(verbose, &memclear_error);
				Return(GMT_RUNTIME_ERROR);
			}
		}

		/* get the background grid registration (0 gridline, 1 pixel) and
		   coordinate type (0 Cartesian, 1 geographic) from the last two fields
		   of the one line grdinfo -C report */
		char backgroundfileuse[MB_PATH_MAXLINE] = "";
		strcpy(backgroundfileuse, backgroundfile);
		double bg_bnd[4] = {0.0, 0.0, 0.0, 0.0};
		int bg_registration = -1;
		int bg_gtype = -1;
		snprintf(plot_cmd, sizeof(plot_cmd), "gmt grdinfo -C %s", shell_word(backgroundfile, qpath, sizeof(qpath)));
		if ((rfp = popen(plot_cmd, "r")) != NULL) {
			char plot_stdout[MB_COMMENT_MAXLINE] = "";
			if (fgets(plot_stdout, MB_COMMENT_MAXLINE, rfp) != NULL) {
				const char *ptr = strchr(plot_stdout, '\t');
				double bg_z[2], bg_inc[2], bg_dim[2];
				if (ptr == NULL
						|| sscanf(ptr, "%lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %d %d", &bg_bnd[0], &bg_bnd[1], &bg_bnd[2],
											&bg_bnd[3], &bg_z[0], &bg_z[1], &bg_inc[0], &bg_inc[1], &bg_dim[0], &bg_dim[1], &bg_registration,
											&bg_gtype) != 12) {
					bg_registration = -1;
					bg_gtype = -1;
				}
			}
			pclose(rfp);
		}

		/* a Cartesian background grid is used if its remark names its projection
		   ("Projection: <id>", as written by mbgrid -J), or if its bounds are in
		   the geographic range (an older geographic grid not flagged as such) */
		char bg_projection_id[MB_PATH_MAXLINE] = "";
		void *bg_pjptr = NULL;
		bool bg_projected = false;
		bool bg_same_projection = false;
		bool bg_use_datum = false;
		double bg_meters_per_unit = 1.0;
		if (bg_gtype >= 0) {
			snprintf(plot_cmd, sizeof(plot_cmd), "gmt grdinfo %s", shell_word(backgroundfile, qpath, sizeof(qpath)));
			if ((rfp = popen(plot_cmd, "r")) != NULL) {
				char plot_stdout[MB_COMMENT_MAXLINE];
				while (fgets(plot_stdout, MB_COMMENT_MAXLINE, rfp) != NULL) {
					/* the projection is on the first line of the remark or on a
					   following line of its own */
					const char *ptr = strstr(plot_stdout, ": Remark: ");
					ptr = ptr != NULL ? ptr + 10 : plot_stdout;
					ptr += strspn(ptr, " \t");
					if (strlen(bg_projection_id) == 0 && strncmp(ptr, "Projection: ", 12) == 0)
						sscanf(ptr + 12, "%1023s", bg_projection_id);
				}
				pclose(rfp);
			}
		}
		if (bg_gtype == 1) {
			/* a geographic background grid may be in a datum other than WGS84 */
			if (strncmp(bg_projection_id, "EPSG:", 5) == 0) {
				int bg_error = MB_ERROR_NO_ERROR;
				mb_path bg_datum_id = "";
				if (mbgrid_datum_init(verbose, bg_projection_id, bounds, &bg_pjptr, bg_datum_id, &bg_error) != MB_SUCCESS) {
					fprintf(stderr, "\nNo transformation from the coordinate system %s of the background grid %s is available\n",
									bg_projection_id, backgroundfile);
					fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
				bg_use_datum = bg_pjptr != NULL;
			}
		}
		else if (bg_gtype == 0) {
			if (strlen(bg_projection_id) > 0) {
				int bg_error = MB_ERROR_NO_ERROR;
				if (mb_proj_init(verbose, bg_projection_id, &bg_pjptr, &bg_error) != MB_SUCCESS) {
					fprintf(stderr, "\nThe projection %s of the background grid %s was not found in the database\n",
									bg_projection_id, backgroundfile);
					fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
				char bg_units[MB_NAME_LENGTH] = "";
				if (mb_proj_units(verbose, bg_projection_id, &bg_meters_per_unit, bg_units, &bg_error) != MB_SUCCESS) {
					fprintf(stderr, "\nThe projection %s of the background grid %s is not a projected\n"
												 "or geographic coordinate system\n", bg_projection_id, backgroundfile);
					fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
				/* a geographic coordinate system needs no projection */
				bg_projected = bg_meters_per_unit > 0.0;
				if (bg_projected)
					mbgrid_missing_files(verbose, bg_projection_id, bg_pjptr, bounds);
				else {
					mb_proj_free(verbose, &bg_pjptr, &bg_error);
					mb_path bg_datum_id = "";
					if (mbgrid_datum_init(verbose, bg_projection_id, bounds, &bg_pjptr, bg_datum_id, &bg_error) != MB_SUCCESS) {
						fprintf(stderr, "\nNo transformation from the coordinate system %s of the background grid %s is available\n",
										bg_projection_id, backgroundfile);
						fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
					bg_use_datum = bg_pjptr != NULL;
				}

				/* the background is used without reprojection if its projection maps
				   the center of the area to the same place as the output projection
				   (the same projection may be named differently, e.g. UTM11N and
				   EPSG:32611, or have other units, e.g. EPSG:3452 and EPSG:26982) */
				if (use_projection && bg_projected) {
					const double lon = 0.5 * (bounds[0] + bounds[1]);
					const double lat = 0.5 * (bounds[2] + bounds[3]);
					double x1, y1, x2, y2;
					mbgrid_proj_forward(verbose, pjptr, meters_per_unit, lon, lat, &x1, &y1, &bg_error);
					mbgrid_proj_forward(verbose, bg_pjptr, bg_meters_per_unit, lon, lat, &x2, &y2, &bg_error);
					bg_same_projection = isfinite(x2) && isfinite(y2) && fabs(x1 - x2) < 1.0 && fabs(y1 - y2) < 1.0;
				}
			}
			else if (bg_bnd[0] < -360.0 || bg_bnd[1] > 360.0 || bg_bnd[2] < -90.0 || bg_bnd[3] > 90.0) {
				fprintf(stderr, "\nThe background grid %s is a Cartesian grid with bounds %f %f %f %f\n", backgroundfile,
								bg_bnd[0], bg_bnd[1], bg_bnd[2], bg_bnd[3]);
				fprintf(stderr, "and its remark does not name a projection (\"Projection: <id>\"), so it cannot be\n");
				fprintf(stderr, "placed on the output grid. Use a geographic grid or one made by mbgrid -J.\n");
				fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
				mb_memory_clear(verbose, &memclear_error);
				Return(GMT_RUNTIME_ERROR);
			}
		}

		/* if needed translate grid to normal registration */
		if (bg_gtype >= 0) {
			if (bg_registration == 1) {
				snprintf(backgroundfileuse, sizeof(backgroundfileuse), "tmpgrdsampleT%d.grd", pid);
				snprintf(plot_cmd, sizeof(plot_cmd), "gmt grdsample %s -G%s -T", shell_word(backgroundfile, qpath, sizeof(qpath)),
								 shell_word(backgroundfileuse, qpath2, sizeof(qpath2)));
				fprintf(stderr, "Executing: %s\n", plot_cmd);
				const int fork_status = system(plot_cmd);
				if (fork_status != 0) {
					fprintf(stderr, "\nExecution of command:\n\t%s\nby system() call failed....\nProgram <%s> Terminated\n",
									plot_cmd, THIS_MODULE_NAME);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
			}
		}
		else {
			fprintf(stderr, "\nBackground data not extracted as per -K option\n");
			if (grdrasterid > 0) {
				fprintf(stderr, "The program grdraster may not have been found\n");
				fprintf(stderr, "or the specified background dataset %d may not exist.\n", grdrasterid);
			}
			else {
				fprintf(stderr, "The specified background dataset %s may not exist.\n", backgroundfile);
			}
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			error = MB_ERROR_BAD_PARAMETER;
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		/* region and spacing of the resampled background in its own coordinates:
		   a geographic background covers the lon lat data bounds; a projected one
		   covers those bounds projected (sampled along the edges) into its
		   projection, with the grid spacing in the units of that projection */
		double sample_bnd[4];
		double sample_dx, sample_dy;
		if (!bg_projected) {
			for (int i = 0; i < 4; i++)
				sample_bnd[i] = bounds[i];
			int bg_error = MB_ERROR_NO_ERROR;
			if (bg_use_datum && mb_proj_datum_bounds(verbose, bg_pjptr, true, sample_bnd, &bg_error) != MB_SUCCESS) {
				fprintf(stderr, "\nThe area of the output grid is not inside the area of use of the coordinate system %s\n"
											 "of the background grid %s\n", bg_projection_id, backgroundfile);
				fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
				mb_memory_clear(verbose, &memclear_error);
				Return(GMT_RUNTIME_ERROR);
			}
			sample_dx = use_projection ? dx * mtodeglon : dx;
			sample_dy = use_projection ? dy * mtodeglat : dy;
		}
		else {
			const int nedge = 20;
			int bg_error = MB_ERROR_NO_ERROR;
			bool first = true;
			for (int i = 0; i <= nedge; i++) {
				const double f = (double)i / nedge;
				const double edge_lon[4] = {bounds[0] + f * (bounds[1] - bounds[0]), bounds[0] + f * (bounds[1] - bounds[0]),
																		bounds[0], bounds[1]};
				const double edge_lat[4] = {bounds[2], bounds[3], bounds[2] + f * (bounds[3] - bounds[2]),
																		bounds[2] + f * (bounds[3] - bounds[2])};
				for (int j = 0; j < 4; j++) {
					mb_proj_forward(verbose, bg_pjptr, edge_lon[j], edge_lat[j], &xx, &yy, &bg_error);
					if (isfinite(xx) && isfinite(yy)) {
						if (first) {
							sample_bnd[0] = sample_bnd[1] = xx;
							sample_bnd[2] = sample_bnd[3] = yy;
							first = false;
						}
						sample_bnd[0] = MIN(sample_bnd[0], xx);
						sample_bnd[1] = MAX(sample_bnd[1], xx);
						sample_bnd[2] = MIN(sample_bnd[2], yy);
						sample_bnd[3] = MAX(sample_bnd[3], yy);
					}
				}
			}
			if (first) {
				fprintf(stderr, "\nThe area of the output grid cannot be projected into the projection %s\n"
											 "of the background grid %s\n", bg_projection_id, backgroundfile);
				fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
				mb_memory_clear(verbose, &memclear_error);
				Return(GMT_RUNTIME_ERROR);
			}
			sample_dx = (use_projection ? dx : dx / mtodeglon) / bg_meters_per_unit;
			sample_dy = (use_projection ? dy : dy / mtodeglat) / bg_meters_per_unit;
		}

		/* make the region a whole number of sample intervals as GMT requires */
		sample_bnd[1] = sample_bnd[0] + sample_dx * ceil((sample_bnd[1] - sample_bnd[0]) / sample_dx);
		sample_bnd[3] = sample_bnd[2] + sample_dy * ceil((sample_bnd[3] - sample_bnd[2]) / sample_dy);

		/* resample extracted grid to have similar resolution as working grid */
		snprintf(plot_cmd, sizeof(plot_cmd), "gmt grdsample %s -Gtmpgrdsample%d.grd -R%.12f/%.12f/%.12f/%.12f -I%.12f/%.12f",
						 shell_word(backgroundfileuse, qpath, sizeof(qpath)), pid, sample_bnd[0], sample_bnd[1], sample_bnd[2], sample_bnd[3], sample_dx, sample_dy);
		fprintf(stderr, "Executing: %s\n", plot_cmd);
		int fork_status = system(plot_cmd);
		if (fork_status != 0) {
			fprintf(stderr, "\nExecution of command:\n\t%s\nby system() call failed....\nProgram <%s> Terminated\n", plot_cmd,
							THIS_MODULE_NAME);
			error = MB_ERROR_BAD_PARAMETER;
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		/* grdsample may fail without an error status, e.g. if the background
		   grid does not overlap the area of the output grid */
		snprintf(plot_cmd, sizeof(plot_cmd), "tmpgrdsample%d.grd", pid);
		FILE *sample_fp = fopen(plot_cmd, "r");
		if (sample_fp == NULL) {
			fprintf(stderr, "\nThe background grid %s could not be resampled over the area of the output grid;\n"
										 "check that it overlaps that area\n", backgroundfile);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			error = MB_ERROR_BAD_PARAMETER;
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		fclose(sample_fp);

		/* extract points with preprocessing if that will help */
		snprintf(plot_cmd, sizeof(plot_cmd),
						 "gmt grd2xyz tmpgrdsample%d.grd -s -bo | gmt blockmean -bi -bo -C -R%.12f/%.12f/%.12f/%.12f -I%.12f/%.12f",
						 pid, sample_bnd[0], sample_bnd[1], sample_bnd[2], sample_bnd[3], sample_dx, sample_dy);
		fprintf(stderr, "Executing: %s\n", plot_cmd);
		if ((rfp = popen(plot_cmd, "r")) != NULL) {
			/* loop over reading */
			nbackground = 0;
			while (fread(&tlon, sizeof(double), 1, rfp) == 1) {
				/* size_t freadsize = */ fread(&tlat, sizeof(double), 1, rfp);
				/* freadsize = */ fread(&tvalue, sizeof(double), 1, rfp);

				/* a background in the output projection is used as is, in meters; a
				   projected one in another projection is first inverse projected to
				   lon lat */
				if (bg_same_projection) {
					tlon *= bg_meters_per_unit;
					tlat *= bg_meters_per_unit;
				}
				if (bg_projected && !bg_same_projection) {
					int bg_error = MB_ERROR_NO_ERROR;
					mb_proj_inverse(verbose, bg_pjptr, tlon, tlat, &tlon, &tlat, &bg_error);
					if (!isfinite(tlon) || !isfinite(tlat))
						continue;
				}
				if (bg_use_datum) {
					int bg_error = MB_ERROR_NO_ERROR;
					if (mb_proj_datum_inverse(verbose, bg_pjptr, &tlon, &tlat, &bg_error) != MB_SUCCESS)
						continue;
				}
				if (!bg_same_projection) {
					if (lonflip == -1 && tlon > 0.0)
						tlon -= 360.0;
					else if (lonflip == 0 && tlon < -180.0)
						tlon += 360.0;
					else if (lonflip == 0 && tlon > 180.0)
						tlon -= 360.0;
					else if (lonflip == 1 && tlon < 0.0)
						tlon += 360.0;
					if (use_projection || use_datum)
						mbgrid_proj_forward(verbose, pjptr, meters_per_unit, tlon, tlat, &tlon, &tlat, &error);
				}
				/* the background arrays grow by 10000 points at a time, up to the
				   most points the spline interpolation takes */
				if (nbackground >= nbackground_alloc && nbackground_alloc > MBGRID_ZGRID_POINTS_MAX - 10000) {
					fprintf(stderr, "\nThe background has too many points for the interpolation (-K): it takes at most %d\n",
									MBGRID_ZGRID_POINTS_MAX);
					fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
#ifdef USESURFACE
				if (nbackground >= nbackground_alloc) {
					nbackground_alloc += 10000;
					status =
							mb_reallocd(verbose, __FILE__, __LINE__, nbackground_alloc * sizeof(float), (void **)&bxdata, &error);
					if (status == MB_SUCCESS)
						status =
								mb_reallocd(verbose, __FILE__, __LINE__, nbackground_alloc * sizeof(float), (void **)&bydata, &error);
					if (status == MB_SUCCESS)
						status =
								mb_reallocd(verbose, __FILE__, __LINE__, nbackground_alloc * sizeof(float), (void **)&bzdata, &error);
					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
						fprintf(stderr, "\nMBIO Error reallocating background data array:\n%s\n", message);
						fprintf(stderr, "\nProgram <%s> Terminated at line %d in source file %s\n", THIS_MODULE_NAME, __LINE__,
										__FILE__);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
				}
				bxdata[nbackground] = (float)(tlon - bdata_origin_x);
				bydata[nbackground] = (float)(tlat - bdata_origin_y);
				bzdata[nbackground] = (float)tvalue;
#else
				if (nbackground >= nbackground_alloc) {
					nbackground_alloc += 10000;
					status =
							mb_reallocd(verbose, __FILE__, __LINE__, 3 * nbackground_alloc * sizeof(float), (void **)&bdata, &error);
					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
						fprintf(stderr, "\nMBIO Error allocating background interpolation work arrays:\n%s\n", message);
						fprintf(stderr, "\nProgram <%s> Terminated at line %d in source file %s\n", THIS_MODULE_NAME, __LINE__,
										__FILE__);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
				}
				bdata[nbackground * 3] = (float)(tlon - bdata_origin_x);
				bdata[nbackground * 3 + 1] = (float)(tlat - bdata_origin_y);
				bdata[nbackground * 3 + 2] = (float)tvalue;
#endif
				nbackground++;
			}
			pclose(rfp);
		}
		else {
			fprintf(stderr, "\nBackground data not extracted as per -K option\n");
			fprintf(stderr, "The program grdraster may not have been found\n");
			fprintf(stderr, "or the specified background dataset %d may not exist.\n", grdrasterid);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			error = MB_ERROR_BAD_PARAMETER;
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		if (bg_projected) {
			if (verbose > 0)
				fprintf(stderr, "Background grid projection %s %s\n", bg_projection_id,
								bg_same_projection ? "matches the output grid" : "converted to the output grid coordinates");
			int bg_error = MB_ERROR_NO_ERROR;
			mb_proj_free(verbose, &bg_pjptr, &bg_error);
		}
		else if (bg_use_datum) {
			if (verbose > 0)
				fprintf(stderr, "Background grid coordinate system %s converted to the output grid coordinates\n", bg_projection_id);
			int bg_error = MB_ERROR_NO_ERROR;
			mb_proj_free(verbose, &bg_pjptr, &bg_error);
		}

		/* delete any temporary files */
		snprintf(plot_cmd, sizeof(plot_cmd), "rm tmpgrd*%d.grd", pid);
		fprintf(stderr, "Executing: %s\n", plot_cmd);
		fork_status = system(plot_cmd);
		if (fork_status != 0) {
			fprintf(stderr, "\nExecution of command:\n\t%s\nby system() call failed....\nProgram <%s> Terminated\n", plot_cmd,
							THIS_MODULE_NAME);
			error = MB_ERROR_BAD_PARAMETER;
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
	}

	/* allocate memory for grid arrays */
	status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&grid, &error);
	if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&sigma, &error);
	if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&firsttime, &error);
	if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(int), (void **)&cnt, &error);
	if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(int), (void **)&num, &error);
	if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, xdim * ydim * sizeof(float), (void **)&output, &error);

	if (error != MB_ERROR_NO_ERROR) {
		mb_error(verbose, error, &message);
		fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
		fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
		mb_memory_clear(verbose, &memclear_error);
		Return(GMT_RUNTIME_ERROR);
	}

	/* open datalist file for list of all files that contribute to the grid */
	snprintf(dfile, sizeof(dfile), "%s.mb-1", fileroot);
	if ((dfp = fopen(dfile, "w")) == NULL) {
		error = MB_ERROR_OPEN_FAIL;
		fprintf(stderr, "\nUnable to open datalist file: %s\n", dfile);
	}

	nbinset = 0;
	nbinzero = 0;
	nbinspline = 0;
	nbinbackground = 0;

/* -------------------------------------------------------------------------- */
	/***** do weighted footprint slope gridding *****/
	if (grid_mode == MBGRID_WEIGHTED_FOOTPRINT_SLOPE) {
		const double sdx = 2.0 * dx;
		const double sdy = 2.0 * dy;
		int sxdim = gxdim / 2;
		int sydim = gydim / 2;
		int sclip = MAX(gxdim, gydim);

		status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&norm, &error);
		if (status == MB_SUCCESS)
			status = mb_mallocd(verbose, __FILE__, __LINE__, sxdim * sydim * sizeof(double), (void **)&gridsmall, &error);

		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		for (int i = 0; i < sxdim; i++)
			for (int j = 0; j < sydim; j++) {
				kgrid = i * sydim + j;
				gridsmall[kgrid] = 0.0;
				cnt[kgrid] = 0;
			}

		fprintf(stderr, "\nDoing first pass to generate low resolution slope grid...\n");
		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, rfile, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);

					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						fprintf(stderr, "\nMultibeam File <%s> not initialized for reading\n", rfile);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					mb_io_ptr = (struct mb_io_struct *)mbio_ptr;
					status = mb_sonartype(verbose, mbio_ptr, mb_io_ptr->store_data, &topo_type, &error);

					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								mbgrid_proj_forward(verbose, pjptr, meters_per_unit, navlon, navlat, &navlon, &navlat, &error);
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}

							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + dx) / sdx);
									iy = (int)((bathlat[ib] - wbnd[2] + dy) / sdy);
									if (ix >= 0 && ix < sxdim && iy >= 0 && iy < sydim) {
										kgrid = ix * sydim + iy;
										gridsmall[kgrid] += topofactor * bath[ib];
										cnt[kgrid]++;
										ndata++; ndatafile++;
										if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
										else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);

		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		if (verbose >= 1) fprintf(stderr, "\nMaking low resolution slope grid...\n");
		ndata = 8;
		for (int i = 0; i < sxdim; i++)
			for (int j = 0; j < sydim; j++) {
				kgrid = i * sydim + j;
				if (cnt[kgrid] > 0) { gridsmall[kgrid] /= (double)cnt[kgrid]; ndata++; }
			}

#ifdef USESURFACE
		status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&sxdata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&sydata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&szdata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, sxdim * sydim * sizeof(float), (void **)&sgrid, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating interpolation work arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)sgrid, 0, sxdim * sydim * sizeof(float));
		memset((char *)sxdata, 0, ndata * sizeof(float));
		memset((char *)sydata, 0, ndata * sizeof(float));
		memset((char *)szdata, 0, ndata * sizeof(float));

		ndata = 0;
		for (int i = 0; i < sxdim; i++)
			for (int j = 0; j < sydim; j++) {
				kgrid = i * sydim + j;
				if (cnt[kgrid] > 0) {
					sxdata[ndata] = (float)(wbnd[0] + sdx * i - bdata_origin_x);
					sydata[ndata] = (float)(wbnd[2] + sdy * j - bdata_origin_y);
					szdata[ndata] = (float)gridsmall[kgrid];
					ndata++;
				}
			}
		fprintf(stderr, "\nDoing Surface spline interpolation with %d data points...\n", ndata);
		mb_surface(verbose, ndata, sxdata, sydata, szdata, (wbnd[0] - bdata_origin_x), (wbnd[1] - bdata_origin_x), (wbnd[2] - bdata_origin_y), (wbnd[3] - bdata_origin_y), sdx, sdy, tension, sgrid);
#else
		status = mb_mallocd(verbose, __FILE__, __LINE__, 3 * ndata * sizeof(float), (void **)&sdata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, sxdim * sydim * sizeof(float), (void **)&sgrid, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&work1, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(int), (void **)&work2, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, (sxdim + sydim) * sizeof(bool), (void **)&work3, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating interpolation work arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)sgrid, 0, sxdim * sydim * sizeof(float));
		memset((char *)sdata, 0, 3 * ndata * sizeof(float));
		memset((char *)work1, 0, ndata * sizeof(float));
		memset((char *)work2, 0, ndata * sizeof(int));
		memset((char *)work3, 0, (sxdim + sydim) * sizeof(bool));

		ndata = 0;
		for (int i = 0; i < sxdim; i++)
			for (int j = 0; j < sydim; j++) {
				kgrid = i * sydim + j;
				if (cnt[kgrid] > 0) {
					sdata[ndata++] = (float)(wbnd[0] + sdx * i - bdata_origin_x);
					sdata[ndata++] = (float)(wbnd[2] + sdy * j - bdata_origin_y);
					sdata[ndata++] = (float)gridsmall[kgrid];
				}
			}
		ndata = ndata / 3;

		{
			float cay = (float)tension;
			float xmin = (float)(wbnd[0] - 0.5 * sdx - bdata_origin_x);
			float ymin = (float)(wbnd[2] - 0.5 * sdy - bdata_origin_y);
			float ddx = (float)sdx;
			float ddy = (float)sdy;
			fprintf(stderr, "\nDoing Zgrid spline interpolation with %d data points...\n", ndata);
			mb_zgrid2(sgrid, &sxdim, &sydim, &xmin, &ymin, &ddx, &ddy, sdata, &ndata, work1, work2, work3, &cay, &sclip);
		}
#endif

		for (int i = 0; i < sxdim; i++)
			for (int j = 0; j < sydim; j++) {
				kgrid = i * sydim + j;
#ifdef USESURFACE
				kint = i + (sydim - j - 1) * sxdim;
#else
				kint = i + j * sxdim;
#endif
				if (cnt[kgrid] == 0) gridsmall[kgrid] = sgrid[kint];
			}

#ifdef USESURFACE
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sxdata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sydata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&szdata, &error);
#else
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sdata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work1, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work2, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work3, &error);
#endif
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sgrid, &error);

		/* second pass footprint gridding using slope estimates */
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				grid[kgrid] = 0.0; norm[kgrid] = 0.0; sigma[kgrid] = 0.0; firsttime[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
			}

		fprintf(stderr, "\nDoing second pass to generate final grid...\n");
		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, rfile, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);
					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
					mb_io_ptr = (struct mb_io_struct *)mbio_ptr;
					status = mb_sonartype(verbose, mbio_ptr, mb_io_ptr->store_data, &topo_type, &error);

					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {

							if (topo_type == MB_TOPOGRAPHY_TYPE_UNKNOWN) {
								status = mb_sonartype(verbose, mbio_ptr, mb_io_ptr->store_data, &topo_type, &error);
								if (topo_type == MB_TOPOGRAPHY_TYPE_UNKNOWN && mb_io_ptr->beamwidth_xtrack > 0.0 && mb_io_ptr->beamwidth_ltrack > 0.0)
									topo_type = MB_TOPOGRAPHY_TYPE_MULTIBEAM;
							}

							if (use_projection || use_datum) {
								mbgrid_proj_forward(verbose, pjptr, meters_per_unit, navlon, navlat, &navlon, &navlat, &error);
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}

							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);

									if (topo_type != MB_TOPOGRAPHY_TYPE_MULTIBEAM) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											norm[kgrid] += file_weight;
											grid[kgrid] += file_weight * topofactor * bath[ib];
											sigma[kgrid] += file_weight * topofactor * topofactor * bath[ib] * bath[ib];
											num[kgrid]++; cnt[kgrid]++; ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										}
									} else {
										int isx = (int)((bathlon[ib] - wbnd[0] + 0.5 * sdx) / sdx);
										int isy = (int)((bathlat[ib] - wbnd[2] + 0.5 * sdy) / sdy);
										isx = MIN(MAX(isx, 0), sxdim - 1);
										isy = MIN(MAX(isy, 0), sydim - 1);
										double dzdx, dzdy;
										if (isx == 0) {
											const int k1 = isx * sydim + isy;
											const int k2 = (isx + 1) * sydim + isy;
											dzdx = (gridsmall[k2] - gridsmall[k1]) / sdx;
										} else if (isx == sxdim - 1) {
											const int k1 = (isx - 1) * sydim + isy;
											const int k2 = isx * sydim + isy;
											dzdx = (gridsmall[k2] - gridsmall[k1]) / sdx;
										} else {
											const int k1 = (isx - 1) * sydim + isy;
											const int k2 = (isx + 1) * sydim + isy;
											dzdx = (gridsmall[k2] - gridsmall[k1]) / (2.0 * sdx);
										}
										if (isy == 0) {
											const int k1 = isx * sydim + isy;
											const int k2 = isx * sydim + (isy + 1);
											dzdy = (gridsmall[k2] - gridsmall[k1]) / sdy;
										} else if (isy == sydim - 1) {
											const int k1 = isx * sydim + (isy - 1);
											const int k2 = isx * sydim + isy;
											dzdy = (gridsmall[k2] - gridsmall[k1]) / sdy;
										} else {
											const int k1 = isx * sydim + (isy - 1);
											const int k2 = isx * sydim + (isy + 1);
											dzdy = (gridsmall[k2] - gridsmall[k1]) / (2.0 * sdy);
										}

										region_ok = (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim);
										time_ok = true;
										if (region_ok && check_time) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true;
													firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0;
													num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}

										if (region_ok && time_ok) {
											if (use_projection) {
												foot_dx = bathlon[ib] - navlon;
												foot_dy = bathlat[ib] - navlat;
											} else {
												foot_dx = (bathlon[ib] - navlon) / mtodeglon;
												foot_dy = (bathlat[ib] - navlat) / mtodeglat;
											}
											foot_lateral = sqrt(foot_dx * foot_dx + foot_dy * foot_dy);
											if (foot_lateral > 0.0) { foot_dxn = foot_dx / foot_lateral; foot_dyn = foot_dy / foot_lateral; }
											else { foot_dxn = 1.0; foot_dyn = 0.0; }
											beam_altitude = bath[ib] - sensordepth;
											foot_range = sqrt(foot_lateral * foot_lateral + beam_altitude * beam_altitude);
											foot_theta = RTD * atan2(foot_lateral, beam_altitude);
											if (foot_range > 0.0 && foot_theta < FOOT_THETA_MAX) {
												footprint_ok = true;
												foot_dtheta = 0.5 * scale * mb_io_ptr->beamwidth_xtrack;
												foot_dphi = 0.5 * scale * mb_io_ptr->beamwidth_ltrack;
												if (foot_dtheta <= 0.0) foot_dtheta = 1.0;
												if (foot_dphi <= 0.0) foot_dphi = 1.0;
												foot_hwidth = (bath[ib] - sensordepth) * tan(DTR * (foot_theta + foot_dtheta)) - foot_lateral;
												foot_hlength = foot_range * tan(DTR * foot_dphi);
											} else {
												footprint_ok = false;
											}
										}

										if (time_ok && region_ok && footprint_ok) {
											if (use_projection) {
												foot_wix = (int)fabs(foot_hwidth * cos(DTR * foot_theta) / dx);
												foot_wiy = (int)fabs(foot_hwidth * sin(DTR * foot_theta) / dx);
												foot_lix = (int)fabs(foot_hlength * sin(DTR * foot_theta) / dy);
												foot_liy = (int)fabs(foot_hlength * cos(DTR * foot_theta) / dy);
											} else {
												foot_wix = (int)fabs(foot_hwidth * cos(DTR * foot_theta) * mtodeglon / dx);
												foot_wiy = (int)fabs(foot_hwidth * sin(DTR * foot_theta) * mtodeglon / dx);
												foot_lix = (int)fabs(foot_hlength * sin(DTR * foot_theta) * mtodeglat / dy);
												foot_liy = (int)fabs(foot_hlength * cos(DTR * foot_theta) * mtodeglat / dy);
											}
											foot_dix = 2 * MAX(foot_wix, foot_lix);
											foot_diy = 2 * MAX(foot_wiy, foot_liy);
											ix1 = MAX(ix - foot_dix, 0);
											ix2 = MIN(ix + foot_dix, gxdim - 1);
											iy1 = MAX(iy - foot_diy, 0);
											iy2 = MIN(iy + foot_diy, gydim - 1);

											for (int ii = ix1; ii <= ix2; ii++)
												for (int jj = iy1; jj <= iy2; jj++) {
													kgrid = ii * gydim + jj;
													xx = (wbnd[0] + ii * dx + 0.5 * dx - bathlon[ib]);
													yy = (wbnd[2] + jj * dy + 0.5 * dy - bathlat[ib]);
													sbath = topofactor * bath[ib] + dzdx * xx + dzdy * yy;
													if (use_projection) { xx0 = xx; yy0 = yy; bdx = 0.5 * dx; bdy = 0.5 * dy; }
													else { xx0 = xx / mtodeglon; yy0 = yy / mtodeglat; bdx = 0.5 * dx / mtodeglon; bdy = 0.5 * dy / mtodeglat; }
													xx1 = xx0 - bdx; xx2 = xx0 + bdx; yy1 = yy0 - bdy; yy2 = yy0 + bdy;

													prx[0] = xx0 * foot_dxn + yy0 * foot_dyn;
													pry[0] = -xx0 * foot_dyn + yy0 * foot_dxn;
													prx[1] = xx1 * foot_dxn + yy1 * foot_dyn;
													pry[1] = -xx1 * foot_dyn + yy1 * foot_dxn;
													prx[2] = xx2 * foot_dxn + yy1 * foot_dyn;
													pry[2] = -xx2 * foot_dyn + yy1 * foot_dxn;
													prx[3] = xx1 * foot_dxn + yy2 * foot_dyn;
													pry[3] = -xx1 * foot_dyn + yy2 * foot_dxn;
													prx[4] = xx2 * foot_dxn + yy2 * foot_dyn;
													pry[4] = -xx2 * foot_dyn + yy2 * foot_dxn;

													mbgrid_weight(verbose, foot_hwidth, foot_hlength, prx[0], pry[0], bdx, bdy, &prx[1], &pry[1], &weight, &use_weight, &error);

													if (use_weight != MBGRID_USE_NO && weight > 0.000001) {
														weight *= file_weight;
														norm[kgrid] += weight;
														grid[kgrid] += weight * sbath;
														sigma[kgrid] += weight * sbath * sbath;
														if (use_weight == MBGRID_USE_YES) {
															num[kgrid]++;
															if (ii == ix && jj == iy) cnt[kgrid]++;
														}
													}
												}
											ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										} else if (time_ok && region_ok) {
											kgrid = ix * gydim + iy;
											norm[kgrid] += file_weight;
											grid[kgrid] += file_weight * topofactor * bath[ib];
											sigma[kgrid] += file_weight * topofactor * topofactor * bath[ib] * bath[ib];
											num[kgrid]++; cnt[kgrid]++; ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										}
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds)
					fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);

		if (verbose >= 1) fprintf(stderr, "\nMaking raw grid...\n");
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (num[kgrid] > 0) {
					grid[kgrid] /= norm[kgrid];
					factor = sigma[kgrid] / norm[kgrid] - grid[kgrid] * grid[kgrid];
					sigma[kgrid] = sqrt(fabs(factor));
					nbinset++;
				} else { grid[kgrid] = clipvalue; sigma[kgrid] = 0.0; }
			}
	}
/* MEDIAN_SENTINEL */
/* -------------------------------------------------------------------------- */
	/***** do weighted footprint gridding *****/
	else if (grid_mode == MBGRID_WEIGHTED_FOOTPRINT) {

		status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&norm, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				grid[kgrid] = 0.0; norm[kgrid] = 0.0; sigma[kgrid] = 0.0; firsttime[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
			}

		fprintf(stderr, "\nDoing single pass to generate grid...\n");
		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, rfile, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);
					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
					mb_io_ptr = (struct mb_io_struct *)mbio_ptr;
					status = mb_sonartype(verbose, mbio_ptr, mb_io_ptr->store_data, &topo_type, &error);

					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {

							if (topo_type == MB_TOPOGRAPHY_TYPE_UNKNOWN) {
								status = mb_sonartype(verbose, mbio_ptr, mb_io_ptr->store_data, &topo_type, &error);
								if (topo_type == MB_TOPOGRAPHY_TYPE_UNKNOWN && mb_io_ptr->beamwidth_xtrack > 0.0 && mb_io_ptr->beamwidth_ltrack > 0.0)
									topo_type = MB_TOPOGRAPHY_TYPE_MULTIBEAM;
							}

							if (use_projection || use_datum) {
								mbgrid_proj_forward(verbose, pjptr, meters_per_unit, navlon, navlat, &navlon, &navlat, &error);
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}

							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);

									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true;
													firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											} else time_ok = true;
										}
									}

									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										if (topo_type != MB_TOPOGRAPHY_TYPE_MULTIBEAM) {
											kgrid = ix * gydim + iy;
											norm[kgrid] += file_weight;
											grid[kgrid] += file_weight * topofactor * bath[ib];
											sigma[kgrid] += file_weight * topofactor * topofactor * bath[ib] * bath[ib];
											num[kgrid]++; cnt[kgrid]++; ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										} else {
											if (use_projection) { foot_dx = bathlon[ib] - navlon; foot_dy = bathlat[ib] - navlat; }
											else { foot_dx = (bathlon[ib] - navlon) / mtodeglon; foot_dy = (bathlat[ib] - navlat) / mtodeglat; }
											foot_lateral = sqrt(foot_dx * foot_dx + foot_dy * foot_dy);
											if (foot_lateral > 0.0) { foot_dxn = foot_dx / foot_lateral; foot_dyn = foot_dy / foot_lateral; }
											else { foot_dxn = 1.0; foot_dyn = 0.0; }
											foot_range = sqrt(foot_lateral * foot_lateral + altitude * altitude);
											if (foot_range > 0.0) {
												foot_theta = RTD * atan2(foot_lateral, (bath[ib] - sensordepth));
												foot_dtheta = 0.5 * scale * mb_io_ptr->beamwidth_xtrack;
												foot_dphi = 0.5 * scale * mb_io_ptr->beamwidth_ltrack;
												if (foot_dtheta <= 0.0) foot_dtheta = 1.0;
												if (foot_dphi <= 0.0) foot_dphi = 1.0;
												foot_hwidth = (bath[ib] - sensordepth) * tan(DTR * (foot_theta + foot_dtheta)) - foot_lateral;
												foot_hlength = foot_range * tan(DTR * foot_dphi);

												if (use_projection) {
													foot_wix = (int)fabs(foot_hwidth * cos(DTR * foot_theta) / dx);
													foot_wiy = (int)fabs(foot_hwidth * sin(DTR * foot_theta) / dx);
													foot_lix = (int)fabs(foot_hlength * sin(DTR * foot_theta) / dy);
													foot_liy = (int)fabs(foot_hlength * cos(DTR * foot_theta) / dy);
												} else {
													foot_wix = (int)fabs(foot_hwidth * cos(DTR * foot_theta) * mtodeglon / dx);
													foot_wiy = (int)fabs(foot_hwidth * sin(DTR * foot_theta) * mtodeglon / dx);
													foot_lix = (int)fabs(foot_hlength * sin(DTR * foot_theta) * mtodeglat / dy);
													foot_liy = (int)fabs(foot_hlength * cos(DTR * foot_theta) * mtodeglat / dy);
												}
												foot_dix = 2 * MAX(foot_wix, foot_lix);
												foot_diy = 2 * MAX(foot_wiy, foot_liy);
												ix1 = MAX(ix - foot_dix, 0);
												ix2 = MIN(ix + foot_dix, gxdim - 1);
												iy1 = MAX(iy - foot_diy, 0);
												iy2 = MIN(iy + foot_diy, gydim - 1);

												for (int ii = ix1; ii <= ix2; ii++)
													for (int jj = iy1; jj <= iy2; jj++) {
														kgrid = ii * gydim + jj;
														xx = (wbnd[0] + ii * dx + 0.5 * dx - bathlon[ib]);
														yy = (wbnd[2] + jj * dy + 0.5 * dy - bathlat[ib]);
														sbath = topofactor * bath[ib];
														if (use_projection) { xx0 = xx; yy0 = yy; bdx = 0.5 * dx; bdy = 0.5 * dy; }
														else { xx0 = xx / mtodeglon; yy0 = yy / mtodeglat; bdx = 0.5 * dx / mtodeglon; bdy = 0.5 * dy / mtodeglat; }
														xx1 = xx0 - bdx; xx2 = xx0 + bdx; yy1 = yy0 - bdy; yy2 = yy0 + bdy;
														prx[0] = xx0 * foot_dxn + yy0 * foot_dyn;
														pry[0] = -xx0 * foot_dyn + yy0 * foot_dxn;
														prx[1] = xx1 * foot_dxn + yy1 * foot_dyn;
														pry[1] = -xx1 * foot_dyn + yy1 * foot_dxn;
														prx[2] = xx2 * foot_dxn + yy1 * foot_dyn;
														pry[2] = -xx2 * foot_dyn + yy1 * foot_dxn;
														prx[3] = xx1 * foot_dxn + yy2 * foot_dyn;
														pry[3] = -xx1 * foot_dyn + yy2 * foot_dxn;
														prx[4] = xx2 * foot_dxn + yy2 * foot_dyn;
														pry[4] = -xx2 * foot_dyn + yy2 * foot_dxn;
														mbgrid_weight(verbose, foot_hwidth, foot_hlength, prx[0], pry[0], bdx, bdy, &prx[1], &pry[1], &weight, &use_weight, &error);
														if (use_weight != MBGRID_USE_NO && weight > 0.000001) {
															weight *= file_weight;
															norm[kgrid] += weight;
															grid[kgrid] += weight * sbath;
															sigma[kgrid] += weight * sbath * sbath;
															if (use_weight == MBGRID_USE_YES) {
																num[kgrid]++;
																if (ii == ix && jj == iy) cnt[kgrid]++;
															}
														}
													}
												ndata++; ndatafile++;
												if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
												else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
											} else if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
												kgrid = ix * gydim + iy;
												norm[kgrid] += file_weight;
												grid[kgrid] += file_weight * topofactor * bath[ib];
												sigma[kgrid] += file_weight * topofactor * topofactor * bath[ib] * bath[ib];
												num[kgrid]++; cnt[kgrid]++; ndata++; ndatafile++;
												if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
												else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
											}
										}
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);

		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		if (verbose >= 1) fprintf(stderr, "\nMaking raw grid...\n");
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (num[kgrid] > 0) {
					grid[kgrid] /= norm[kgrid];
					factor = sigma[kgrid] / norm[kgrid] - grid[kgrid] * grid[kgrid];
					sigma[kgrid] = sqrt(fabs(factor));
					nbinset++;
				} else { grid[kgrid] = clipvalue; sigma[kgrid] = 0.0; }
			}
	}

/* -------------------------------------------------------------------------- */
	/***** else do median filtering gridding *****/
	else if (grid_mode == MBGRID_MEDIAN_FILTER) {

		status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double *), (void **)&data, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				grid[kgrid] = 0.0; sigma[kgrid] = 0.0; firsttime[kgrid] = 0.0; cnt[kgrid] = 0; num[kgrid] = 0;
				data[kgrid] = NULL;
			}

		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, file, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);
					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) { sslon[ib] += shift_lon; sslat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
										kgrid = ix * gydim + iy;
										time_ok = true;
										if (check_time) time_ok = true;
										else {
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else { time_ok = true; firsttime[kgrid] = time_d; ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid]; cnt[kgrid] = 0; }
											} else time_ok = true;
										}
										if (time_ok && cnt[kgrid] >= num[kgrid]) {
											num[kgrid] += REALLOC_STEP_SIZE;
											if ((data[kgrid] = (double *)realloc(data[kgrid], num[kgrid] * sizeof(double))) == NULL) {
												error = MB_ERROR_MEMORY_FAIL;
												mb_error(verbose, error, &message);
												fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
												mb_memory_clear(verbose, &memclear_error);
												Return(GMT_RUNTIME_ERROR);
											}
										}
										if (time_ok) {
											value = data[kgrid];
											value[cnt[kgrid]] = topofactor * bath[ib];
											cnt[kgrid]++; ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										}
									}
								}
						} else if (datatype == MBGRID_DATA_AMPLITUDE && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								for (ib = 0; ib < beams_amp; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
										kgrid = ix * gydim + iy;
										time_ok = true;
										if (!check_time) time_ok = true;
										else {
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else { time_ok = true; firsttime[kgrid] = time_d; ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid]; cnt[kgrid] = 0; }
											} else time_ok = true;
										}
										if (time_ok && cnt[kgrid] >= num[kgrid]) {
											num[kgrid] += REALLOC_STEP_SIZE;
											if ((data[kgrid] = (double *)realloc(data[kgrid], num[kgrid] * sizeof(double))) == NULL) {
												error = MB_ERROR_MEMORY_FAIL;
												mb_error(verbose, error, &message);
												fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
												mb_memory_clear(verbose, &memclear_error);
												Return(GMT_RUNTIME_ERROR);
											}
										}
										if (time_ok) {
											value = data[kgrid];
											value[cnt[kgrid]] = amp[ib];
											cnt[kgrid]++; ndata++; ndatafile++;
											if (first) { first = false; dmin = amp[ib]; dmax = amp[ib]; }
											else { dmin = MIN(amp[ib], dmin); dmax = MAX(amp[ib], dmax); }
										}
									}
								}
						} else if (datatype == MBGRID_DATA_SIDESCAN && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								for (ib = 0; ib < pixels_ss; ib++)
									if (ss[ib] > MB_SIDESCAN_NULL)
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, sslon[ib], sslat[ib], &sslon[ib], &sslat[ib], &error);
							}
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) {
									ix = (int)((sslon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((sslat[ib] - wbnd[2] + 0.5 * dy) / dy);
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
										kgrid = ix * gydim + iy;
										time_ok = true;
										if (!check_time) time_ok = true;
										else {
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else { time_ok = true; firsttime[kgrid] = time_d; ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid]; cnt[kgrid] = 0; }
											} else time_ok = true;
										}
										if (time_ok && cnt[kgrid] >= num[kgrid]) {
											num[kgrid] += REALLOC_STEP_SIZE;
											if ((data[kgrid] = (double *)realloc(data[kgrid], num[kgrid] * sizeof(double))) == NULL) {
												error = MB_ERROR_MEMORY_FAIL;
												mb_error(verbose, error, &message);
												fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
												mb_memory_clear(verbose, &memclear_error);
												Return(GMT_RUNTIME_ERROR);
											}
										}
										if (time_ok) {
											value = data[kgrid];
											value[cnt[kgrid]] = ss[ib];
											cnt[kgrid]++; ndata++; ndatafile++;
											if (first) { first = false; dmin = ss[ib]; dmax = ss[ib]; }
											else { dmin = MIN(ss[ib], dmin); dmax = MAX(ss[ib], dmax); }
										}
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
			else if (format == 0 && path[0] != '#') {
				if ((rfp = fopen(path, "r")) == NULL) {
					error = MB_ERROR_OPEN_FAIL;
					fprintf(stderr, "\nUnable to open lon,lat,value triples data path: %s\n", path);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				while (fscanf(rfp, "%lf %lf %lf", &tlon, &tlat, &tvalue) != EOF) {
					if (shift_mode == MBGRID_SHIFT_DATA) { tlon += shift_lon; tlat += shift_lat; }
					if (use_projection || use_datum) mbgrid_proj_forward(verbose, pjptr, meters_per_unit, tlon, tlat, &tlon, &tlat, &error);
					ix = (int)((tlon - wbnd[0] + 0.5 * dx) / dx);
					iy = (int)((tlat - wbnd[2] + 0.5 * dy) / dy);
					if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
						kgrid = ix * gydim + iy;
						if (!check_time) time_ok = true;
						else time_ok = (firsttime[kgrid] <= 0.0);
						if (time_ok && cnt[kgrid] >= num[kgrid]) {
							num[kgrid] += REALLOC_STEP_SIZE;
							if ((data[kgrid] = (double *)realloc(data[kgrid], num[kgrid] * sizeof(double))) == NULL) {
								error = MB_ERROR_MEMORY_FAIL;
								mb_error(verbose, error, &message);
								fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
								mb_memory_clear(verbose, &memclear_error);
								Return(GMT_RUNTIME_ERROR);
							}
						}
						if (time_ok) {
							value = data[kgrid];
							value[cnt[kgrid]] = topofactor * tvalue;
							cnt[kgrid]++; ndata++; ndatafile++;
							if (first) { first = false; dmin = topofactor * tvalue; dmax = topofactor * tvalue; }
							else { dmin = MIN(topofactor * tvalue, dmin); dmax = MAX(topofactor * tvalue, dmax); }
						}
					}
				}
				fclose(rfp);
				status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);

		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		if (verbose >= 1) fprintf(stderr, "\nMaking raw grid...\n");
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (cnt[kgrid] > 0) {
					value = data[kgrid];
					qsort((char *)value, cnt[kgrid], sizeof(double), mb_double_compare);
					grid[kgrid] = value[cnt[kgrid] / 2];
					sigma[kgrid] = 0.0;
					for (int k = 0; k < cnt[kgrid]; k++)
						sigma[kgrid] += (value[k] - grid[kgrid]) * (value[k] - grid[kgrid]);
					if (cnt[kgrid] > 1) sigma[kgrid] = sqrt(sigma[kgrid] / (cnt[kgrid] - 1));
					else sigma[kgrid] = 0.0;
					nbinset++;
				} else grid[kgrid] = clipvalue;
			}

		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (cnt[kgrid] > 0) free(data[kgrid]);
			}
	}
/* -------------------------------------------------------------------------- */
	/***** do weighted mean or min/max gridding *****/
	else if (grid_mode == MBGRID_WEIGHTED_MEAN || grid_mode == MBGRID_MINIMUM_FILTER || grid_mode == MBGRID_MAXIMUM_FILTER) {

		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&norm, &error);

		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				grid[kgrid] = 0.0; norm[kgrid] = 0.0; sigma[kgrid] = 0.0; firsttime[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
			}

		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, rfile, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);
					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) { sslon[ib] += shift_lon; sslat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);

									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true;
													firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}
									}

									if (grid_mode == MBGRID_WEIGHTED_MEAN && ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										ix1 = MAX(ix - xtradim, 0);
										ix2 = MIN(ix + xtradim, gxdim - 1);
										iy1 = MAX(iy - xtradim, 0);
										iy2 = MIN(iy + xtradim, gydim - 1);
										for (int ii = ix1; ii <= ix2; ii++)
											for (int jj = iy1; jj <= iy2; jj++) {
												kgrid = ii * gydim + jj;
												xx = wbnd[0] + ii * dx - bathlon[ib];
												yy = wbnd[2] + jj * dy - bathlat[ib];
												weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
												norm[kgrid] += weight;
												grid[kgrid] += weight * topofactor * bath[ib];
												sigma[kgrid] += weight * topofactor * topofactor * bath[ib] * bath[ib];
												num[kgrid]++;
												if (ii == ix && jj == iy) cnt[kgrid]++;
											}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
										else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
									} else if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if ((num[kgrid] > 0 && grid_mode == MBGRID_MINIMUM_FILTER && grid[kgrid] > topofactor * bath[ib]) ||
											(num[kgrid] > 0 && grid_mode == MBGRID_MAXIMUM_FILTER && grid[kgrid] < topofactor * bath[ib]) ||
											num[kgrid] <= 0) {
											norm[kgrid] = 1.0;
											grid[kgrid] = topofactor * bath[ib];
											sigma[kgrid] = topofactor * topofactor * bath[ib] * bath[ib];
											num[kgrid] = 1; cnt[kgrid] = 1;
										}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
										else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
									}
								}
						} else if (datatype == MBGRID_DATA_AMPLITUDE && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								for (ib = 0; ib < beams_amp; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							}
							for (ib = 0; ib < beams_amp; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);

									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true; firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}
									}

									if (grid_mode == MBGRID_WEIGHTED_MEAN && ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										ix1 = MAX(ix - xtradim, 0);
										ix2 = MIN(ix + xtradim, gxdim - 1);
										iy1 = MAX(iy - xtradim, 0);
										iy2 = MIN(iy + xtradim, gydim - 1);
										for (int ii = ix1; ii <= ix2; ii++)
											for (int jj = iy1; jj <= iy2; jj++) {
												kgrid = ii * gydim + jj;
												xx = wbnd[0] + ii * dx - bathlon[ib];
												yy = wbnd[2] + jj * dy - bathlat[ib];
												weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
												norm[kgrid] += weight;
												grid[kgrid] += weight * amp[ib];
												sigma[kgrid] += weight * amp[ib] * amp[ib];
												num[kgrid]++;
												if (ii == ix && jj == iy) cnt[kgrid]++;
											}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = amp[ib]; dmax = amp[ib]; }
										else { dmin = MIN(amp[ib], dmin); dmax = MAX(amp[ib], dmax); }
									} else if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if ((num[kgrid] > 0 && grid_mode == MBGRID_MINIMUM_FILTER && grid[kgrid] > amp[ib]) ||
											(num[kgrid] > 0 && grid_mode == MBGRID_MAXIMUM_FILTER && grid[kgrid] < amp[ib]) ||
											num[kgrid] <= 0) {
											norm[kgrid] = 1.0;
											grid[kgrid] = amp[ib];
											sigma[kgrid] = amp[ib] * amp[ib];
											num[kgrid] = 1; cnt[kgrid] = 1;
										}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = amp[ib]; dmax = amp[ib]; }
										else { dmin = MIN(amp[ib], dmin); dmax = MAX(amp[ib], dmax); }
									}
								}
						} else if (datatype == MBGRID_DATA_SIDESCAN && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum) {
								for (ib = 0; ib < pixels_ss; ib++)
									if (ss[ib] > MB_SIDESCAN_NULL)
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, sslon[ib], sslat[ib], &sslon[ib], &sslat[ib], &error);
							}
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) {
									ix = (int)((sslon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((sslat[ib] - wbnd[2] + 0.5 * dy) / dy);

									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true; firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}
									}

									if (grid_mode == MBGRID_WEIGHTED_MEAN && ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										ix1 = MAX(ix - xtradim, 0);
										ix2 = MIN(ix + xtradim, gxdim - 1);
										iy1 = MAX(iy - xtradim, 0);
										iy2 = MIN(iy + xtradim, gydim - 1);
										for (int ii = ix1; ii <= ix2; ii++)
											for (int jj = iy1; jj <= iy2; jj++) {
												kgrid = ii * gydim + jj;
												xx = wbnd[0] + ii * dx - sslon[ib];
												yy = wbnd[2] + jj * dy - sslat[ib];
												weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
												norm[kgrid] += weight;
												grid[kgrid] += weight * ss[ib];
												sigma[kgrid] += weight * ss[ib] * ss[ib];
												num[kgrid]++;
												if (ii == ix && jj == iy) cnt[kgrid]++;
											}
										ndata++; ndatafile++;
									} else if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if ((num[kgrid] > 0 && grid_mode == MBGRID_MINIMUM_FILTER && grid[kgrid] > ss[ib]) ||
											(num[kgrid] > 0 && grid_mode == MBGRID_MAXIMUM_FILTER && grid[kgrid] < ss[ib]) ||
											num[kgrid] <= 0) {
											norm[kgrid] = 1.0;
											grid[kgrid] = ss[ib];
											sigma[kgrid] = ss[ib] * ss[ib];
											num[kgrid] = 1; cnt[kgrid] = 1;
										}
										ndata++; ndatafile++;
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
			else if (format == 0 && path[0] != '#') {
				if ((rfp = fopen(path, "r")) == NULL) {
					error = MB_ERROR_OPEN_FAIL;
					fprintf(stderr, "\nUnable to open lon,lat,value triples data file1: %s\n", path);
					mb_memory_clear(verbose, &memclear_error);
					Return(GMT_RUNTIME_ERROR);
				}
				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				while (fscanf(rfp, "%lf %lf %lf", &tlon, &tlat, &tvalue) != EOF) {
					if (shift_mode == MBGRID_SHIFT_DATA) { tlon += shift_lon; tlat += shift_lat; }
					if (use_projection || use_datum) mbgrid_proj_forward(verbose, pjptr, meters_per_unit, tlon, tlat, &tlon, &tlat, &error);

					ix = (int)((tlon - wbnd[0] + 0.5 * dx) / dx);
					iy = (int)((tlat - wbnd[2] + 0.5 * dy) / dy);

					if (check_time) {
						if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
							kgrid = ix * gydim + iy;
							time_ok = (firsttime[kgrid] <= 0.0);
						} else time_ok = true;
					} else time_ok = true;

					if (grid_mode == MBGRID_WEIGHTED_MEAN && ix >= -xtradim && ix < gxdim + xtradim && iy >= -xtradim && iy < gydim + xtradim && time_ok) {
						ix1 = MAX(ix - xtradim, 0);
						ix2 = MIN(ix + xtradim, gxdim - 1);
						iy1 = MAX(iy - xtradim, 0);
						iy2 = MIN(iy + xtradim, gydim - 1);
						for (int ii = ix1; ii <= ix2; ii++)
							for (int jj = iy1; jj <= iy2; jj++) {
								kgrid = ii * gydim + jj;
								xx = wbnd[0] + ii * dx - tlon;
								yy = wbnd[2] + jj * dy - tlat;
								weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
								norm[kgrid] += weight;
								grid[kgrid] += weight * topofactor * tvalue;
								sigma[kgrid] += weight * topofactor * topofactor * tvalue * tvalue;
								num[kgrid]++;
								if (ii == ix && jj == iy) cnt[kgrid]++;
							}
						ndata++; ndatafile++;
					} else if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
						kgrid = ix * gydim + iy;
						if ((num[kgrid] > 0 && grid_mode == MBGRID_MINIMUM_FILTER && grid[kgrid] > topofactor * tvalue) ||
							(num[kgrid] > 0 && grid_mode == MBGRID_MAXIMUM_FILTER && grid[kgrid] < topofactor * tvalue) ||
							num[kgrid] <= 0) {
							norm[kgrid] = 1.0;
							grid[kgrid] = topofactor * tvalue;
							sigma[kgrid] = topofactor * topofactor * tvalue * tvalue;
							num[kgrid] = 1; cnt[kgrid] = 1;
						}
						ndata++; ndatafile++;
					}
					(void)dmin; (void)dmax; (void)first;
				}
				fclose(rfp);
				status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);

		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		if (verbose >= 1) fprintf(stderr, "\nMaking raw grid...\n");
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (cnt[kgrid] > 0) {
					grid[kgrid] /= norm[kgrid];
					factor = sigma[kgrid] / norm[kgrid] - grid[kgrid] * grid[kgrid];
					sigma[kgrid] = sqrt(fabs(factor));
					nbinset++;
				} else { grid[kgrid] = clipvalue; sigma[kgrid] = 0.0; }
			}
	}
/* -------------------------------------------------------------------------- */
	/***** do minimum weighted mean or maximum weighted mean gridding *****/
	else if (grid_mode == MBGRID_MINIMUM_WEIGHTED_MEAN || grid_mode == MBGRID_MAXIMUM_WEIGHTED_MEAN) {

		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&norm, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(double), (void **)&minormax, &error);

		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				grid[kgrid] = 0.0; norm[kgrid] = 0.0; sigma[kgrid] = 0.0; minormax[kgrid] = 0.0;
				firsttime[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
			}

		/* First pass: find min/max in each cell */
		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, rfile, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);
					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) { sslon[ib] += shift_lon; sslat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum)
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);
									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true; firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}
									}
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if (cnt[kgrid] <= 0 ||
											(grid_mode == MBGRID_MINIMUM_WEIGHTED_MEAN && minormax[kgrid] > topofactor * bath[ib]) ||
											(grid_mode == MBGRID_MAXIMUM_WEIGHTED_MEAN && minormax[kgrid] < topofactor * bath[ib])) {
											minormax[kgrid] = topofactor * bath[ib];
											cnt[kgrid]++;
										}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
										else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
									}
								}
						} else if (datatype == MBGRID_DATA_AMPLITUDE && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum)
								for (ib = 0; ib < beams_amp; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							for (ib = 0; ib < beams_amp; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);
									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true; firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}
									}
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if (cnt[kgrid] <= 0 ||
											(grid_mode == MBGRID_MINIMUM_WEIGHTED_MEAN && minormax[kgrid] > amp[ib]) ||
											(grid_mode == MBGRID_MAXIMUM_WEIGHTED_MEAN && minormax[kgrid] < amp[ib])) {
											minormax[kgrid] = amp[ib]; cnt[kgrid]++;
										}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = amp[ib]; dmax = amp[ib]; }
										else { dmin = MIN(amp[ib], dmin); dmax = MAX(amp[ib], dmax); }
									}
								}
						} else if (datatype == MBGRID_DATA_SIDESCAN && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum)
								for (ib = 0; ib < pixels_ss; ib++)
									if (ss[ib] > MB_SIDESCAN_NULL)
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, sslon[ib], sslat[ib], &sslon[ib], &sslat[ib], &error);
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) {
									ix = (int)((sslon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((sslat[ib] - wbnd[2] + 0.5 * dy) / dy);
									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else {
													time_ok = true; firsttime[kgrid] = time_d;
													ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid];
													norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0;
												}
											}
										}
									}
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if (cnt[kgrid] <= 0 ||
											(grid_mode == MBGRID_MINIMUM_WEIGHTED_MEAN && minormax[kgrid] > ss[ib]) ||
											(grid_mode == MBGRID_MAXIMUM_WEIGHTED_MEAN && minormax[kgrid] < ss[ib])) {
											minormax[kgrid] = ss[ib]; cnt[kgrid]++;
										}
										ndata++; ndatafile++;
										if (first) { first = false; dmin = ss[ib]; dmax = ss[ib]; }
										else { dmin = MIN(ss[ib], dmin); dmax = MAX(ss[ib], dmax); }
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);
		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		/* Second pass: accumulate values within threshold */
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) { kgrid = i * gydim + j; cnt[kgrid] = 0; }

		fprintf(stderr, "\nDoing second pass to generate final grid...\n");
		ndata = 0;
		if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
			error = MB_ERROR_OPEN_FAIL;
			fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
			ndatafile = 0;
			if (format > 0 && path[0] != '#') {
				if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
				rformat = format;
				strcpy(rfile, file);
				status = mb_check_info(verbose, rfile, lonflip, bounds, &file_in_bounds, &error);
				if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

				bool first = true;
				double dmin = 0.0, dmax = 0.0;
				if (file_in_bounds) {
					if (datatype == MBGRID_DATA_TOPOGRAPHY || datatype == MBGRID_DATA_BATHYMETRY)
						mb_get_fbt(verbose, rfile, &rformat, &error);
					if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error returned from function <mb_read_init_altnav>:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);

					if (error != MB_ERROR_NO_ERROR) {
						mb_error(verbose, error, &message);
						fprintf(stderr, "\nMBIO Error allocating data arrays:\n%s\n", message);
						mb_memory_clear(verbose, &memclear_error);
						Return(GMT_RUNTIME_ERROR);
					}

					while (error <= MB_ERROR_NO_ERROR) {
						status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
						if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

						if (verbose >= 2) {
							fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
							fprintf(stderr, "dbg2       kind:           %d\n", kind);
							fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
							fprintf(stderr, "dbg2       beams_amp:      %d\n", beams_amp);
							fprintf(stderr, "dbg2       pixels_ss:      %d\n", pixels_ss);
							fprintf(stderr, "dbg2       error:          %d\n", error);
							fprintf(stderr, "dbg2       status:         %d\n", status);
						}

						if (shift_mode == MBGRID_SHIFT_DATA) {
							navlon += shift_lon; navlat += shift_lat;
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) { sslon[ib] += shift_lon; sslat[ib] += shift_lat; }
						}

						if ((datatype == MBGRID_DATA_BATHYMETRY || datatype == MBGRID_DATA_TOPOGRAPHY) && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum)
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							for (ib = 0; ib < beams_bath; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);
									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else { time_ok = true; firsttime[kgrid] = time_d; ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid]; norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0; }
											}
										}
									}
									if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if (fabs(minormax[kgrid] - topofactor * bath[ib]) < minormax_weighted_mean_threshold) {
											ix1 = MAX(ix - xtradim, 0); ix2 = MIN(ix + xtradim, gxdim - 1);
											iy1 = MAX(iy - xtradim, 0); iy2 = MIN(iy + xtradim, gydim - 1);
											for (int ii = ix1; ii <= ix2; ii++)
												for (int jj = iy1; jj <= iy2; jj++) {
													kgrid = ii * gydim + jj;
													xx = wbnd[0] + ii * dx - bathlon[ib];
													yy = wbnd[2] + jj * dy - bathlat[ib];
													weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
													norm[kgrid] += weight;
													grid[kgrid] += weight * topofactor * bath[ib];
													sigma[kgrid] += weight * topofactor * topofactor * bath[ib] * bath[ib];
													num[kgrid]++;
													if (ii == ix && jj == iy) cnt[kgrid]++;
												}
											ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										}
									}
								}
						} else if (datatype == MBGRID_DATA_AMPLITUDE && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum)
								for (ib = 0; ib < beams_amp; ib++)
									if (mb_beam_ok(beamflag[ib]))
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
							for (ib = 0; ib < beams_amp; ib++)
								if (mb_beam_ok(beamflag[ib])) {
									ix = (int)((bathlon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((bathlat[ib] - wbnd[2] + 0.5 * dy) / dy);
									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else { time_ok = true; firsttime[kgrid] = time_d; ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid]; norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0; }
											}
										}
									}
									if (grid_mode == MBGRID_WEIGHTED_MEAN && ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if (fabs(minormax[kgrid] - amp[ib]) < minormax_weighted_mean_threshold) {
											ix1 = MAX(ix - xtradim, 0); ix2 = MIN(ix + xtradim, gxdim - 1);
											iy1 = MAX(iy - xtradim, 0); iy2 = MIN(iy + xtradim, gydim - 1);
											for (int ii = ix1; ii <= ix2; ii++)
												for (int jj = iy1; jj <= iy2; jj++) {
													kgrid = ii * gydim + jj;
													xx = wbnd[0] + ii * dx - bathlon[ib];
													yy = wbnd[2] + jj * dy - bathlat[ib];
													weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
													norm[kgrid] += weight;
													grid[kgrid] += weight * amp[ib];
													sigma[kgrid] += weight * amp[ib] * amp[ib];
													num[kgrid]++;
													if (ii == ix && jj == iy) cnt[kgrid]++;
												}
											ndata++; ndatafile++;
											if (first) { first = false; dmin = amp[ib]; dmax = amp[ib]; }
											else { dmin = MIN(amp[ib], dmin); dmax = MAX(amp[ib], dmax); }
										}
									}
								}
						} else if (datatype == MBGRID_DATA_SIDESCAN && error == MB_ERROR_NO_ERROR) {
							if (use_projection || use_datum)
								for (ib = 0; ib < pixels_ss; ib++)
									if (ss[ib] > MB_SIDESCAN_NULL)
										mbgrid_proj_forward(verbose, pjptr, meters_per_unit, sslon[ib], sslat[ib], &sslon[ib], &sslat[ib], &error);
							for (ib = 0; ib < pixels_ss; ib++)
								if (ss[ib] > MB_SIDESCAN_NULL) {
									ix = (int)((sslon[ib] - wbnd[0] + 0.5 * dx) / dx);
									iy = (int)((sslat[ib] - wbnd[2] + 0.5 * dy) / dy);
									time_ok = true;
									if (check_time) {
										if (ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim) {
											kgrid = ix * gydim + iy;
											if (firsttime[kgrid] <= 0.0) { firsttime[kgrid] = time_d; time_ok = true; }
											else if (fabs(time_d - firsttime[kgrid]) > timediff) {
												if (first_in_stays) time_ok = false;
												else { time_ok = true; firsttime[kgrid] = time_d; ndata -= cnt[kgrid]; ndatafile -= cnt[kgrid]; norm[kgrid] = 0.0; grid[kgrid] = 0.0; sigma[kgrid] = 0.0; num[kgrid] = 0; cnt[kgrid] = 0; }
											}
										}
									}
									if (grid_mode == MBGRID_WEIGHTED_MEAN && ix >= 0 && ix < gxdim && iy >= 0 && iy < gydim && time_ok) {
										kgrid = ix * gydim + iy;
										if (fabs(minormax[kgrid] - ss[ib]) < minormax_weighted_mean_threshold) {
											ix1 = MAX(ix - xtradim, 0); ix2 = MIN(ix + xtradim, gxdim - 1);
											iy1 = MAX(iy - xtradim, 0); iy2 = MIN(iy + xtradim, gydim - 1);
											for (int ii = ix1; ii <= ix2; ii++)
												for (int jj = iy1; jj <= iy2; jj++) {
													kgrid = ii * gydim + jj;
													xx = wbnd[0] + ii * dx - bathlon[ib];
													yy = wbnd[2] + jj * dy - bathlat[ib];
													weight = file_weight * exp(-(xx * xx + yy * yy) * factor);
													norm[kgrid] += weight;
													grid[kgrid] += weight * ss[ib];
													sigma[kgrid] += weight * ss[ib] * ss[ib];
													num[kgrid]++;
													if (ii == ix && jj == iy) cnt[kgrid]++;
												}
											ndata++; ndatafile++;
											if (first) { first = false; dmin = ss[ib]; dmax = ss[ib]; }
											else { dmin = MIN(ss[ib], dmin); dmax = MAX(ss[ib], dmax); }
										}
									}
								}
						}
					}
					mb_close(verbose, &mbio_ptr, &error);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
				}
				if (verbose > 0 || file_in_bounds) {
					if (astatus == MB_ALTNAV_USE)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
					else
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
				}
				if (ndatafile > 0 && dfp != NULL) {
					if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
						fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
					else if (pstatus == MB_PROCESSED_USE)
						fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
					else
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
					fflush(dfp);
				}
			}
		}
		if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
		fprintf(stderr, "\n%d total data points processed\n", ndata);
		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		if (verbose >= 1) fprintf(stderr, "\nMaking raw grid...\n");
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (cnt[kgrid] > 0) {
					grid[kgrid] /= norm[kgrid];
					factor = sigma[kgrid] / norm[kgrid] - grid[kgrid] * grid[kgrid];
					sigma[kgrid] = sqrt(fabs(factor));
					nbinset++;
				} else { grid[kgrid] = clipvalue; sigma[kgrid] = 0.0; }
			}
	}
/* -------------------------------------------------------------------------- */
	/***** else do CUBE gridding *****/
	else if (grid_mode == MBGRID_CUBE) {

		/* CUBE works in metres on depths, positive down, whatever the output convention:
		   sounding positions are local metres from the working grid origin, the engine's
		   node (0, 0), and topofactor (sign, feet) is applied to what CUBE returns */
		const size_t cube_nn = (size_t)gxdim * (size_t)gydim;
		void *cube_ptr = NULL;
		void *cube_median = NULL;
		float *cube_depth = NULL;
		float *cube_unct = NULL;
		float *pred_depth = NULL;
		float *pgrid = NULL;
		int npred = 0;

#define MBGRID_CUBE_QUIT { \
			int cube_quit_error = MB_ERROR_NO_ERROR; \
			if (cube_ptr != NULL) mb_cube_deall(verbose, &cube_ptr, &cube_quit_error); \
			if (cube_median != NULL) mb_cube_median_deall(verbose, &cube_median, &cube_quit_error); \
			if (pgrid != NULL) mb_freed(verbose, __FILE__, __LINE__, (void **)&pgrid, &cube_quit_error); \
			free(cube_depth); free(cube_unct); free(pred_depth); free(cube_ratio); free(cube_nhyp); \
			cube_ratio = cube_nhyp = NULL; \
			mb_memory_clear(verbose, &memclear_error); \
			Return(GMT_RUNTIME_ERROR); }
#define MBGRID_CUBE_FAIL(what) { \
			mb_error(verbose, error, &message); \
			fprintf(stderr, "\nMBIO Error " what ":\n%s\n", message); \
			MBGRID_CUBE_QUIT }

		/* the CUBE grid and its output */
		status = mb_cube_init(verbose, &cube->param, gxdim, gydim, cube_dx, cube_dy, &cube_ptr, &error);
		cube_depth = (float *)malloc(cube_nn * sizeof(float));
		cube_unct = (float *)malloc(cube_nn * sizeof(float));
		cube_ratio = (float *)calloc(cube_nn, sizeof(float));
		cube_nhyp = (float *)calloc(cube_nn, sizeof(float));
		if (status == MB_SUCCESS && (cube_depth == NULL || cube_unct == NULL || cube_ratio == NULL || cube_nhyp == NULL))
			error = MB_ERROR_MEMORY_FAIL;
		if (error != MB_ERROR_NO_ERROR) MBGRID_CUBE_FAIL("allocating CUBE grid")

		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				grid[kgrid] = 0.0; sigma[kgrid] = 0.0; firsttime[kgrid] = 0.0; cnt[kgrid] = 0; num[kgrid] = 0;
			}

		/* a predicted surface from a grid file, sampled bilinearly at the nodes; nodes with a
		   missing surrounding grid value get no prediction */
		if (cube->prediction == MB_CUBE_PREDICTION_FILE) {
			int pgrid_mode;
			char pgrid_id[MB_PATH_MAXLINE] = "";
			float pgrid_nodata;
			int pgrid_nxy, pgrid_nx, pgrid_ny;
			double pgrid_min, pgrid_max, pgrid_xmin, pgrid_xmax, pgrid_ymin, pgrid_ymax, pgrid_dx, pgrid_dy;
			if (mb_read_gmt_grd(verbose, cube->prediction_file, &pgrid_mode, pgrid_id, &pgrid_nodata, &pgrid_nxy, &pgrid_nx,
			                    &pgrid_ny, &pgrid_min, &pgrid_max, &pgrid_xmin, &pgrid_xmax, &pgrid_ymin, &pgrid_ymax,
			                    &pgrid_dx, &pgrid_dy, &pgrid, NULL, NULL, &error) != MB_SUCCESS)
				MBGRID_CUBE_FAIL("reading the CUBE predicted surface")
			if ((pgrid_mode == MB_PROJECTION_PROJECTED) != use_projection) {
				fprintf(stderr, "\nThe predicted surface %s must use the same coordinates, %s, as the output grid\n",
				        cube->prediction_file, use_projection ? "projected" : "geographic");
				MBGRID_CUBE_QUIT
			}

			/* registration from the GMT grid definition
			   n_columns = (east - west) / increment + 1 - registration,
			   0 for gridline and 1 for pixel registration */
			const long pgrid_reg_x = lrint((pgrid_xmax - pgrid_xmin) / pgrid_dx) + 1 - pgrid_nx;
			const long pgrid_reg_y = lrint((pgrid_ymax - pgrid_ymin) / pgrid_dy) + 1 - pgrid_ny;
			if (pgrid_reg_x != pgrid_reg_y || (pgrid_reg_x != 0 && pgrid_reg_x != 1)) {
				fprintf(stderr, "\nThe header of the predicted surface %s is not consistent with gridline or pixel registration\n",
				        cube->prediction_file);
				MBGRID_CUBE_QUIT
			}
			double pgrid_x0 = pgrid_xmin + 0.5 * pgrid_reg_x * pgrid_dx;
			double pgrid_y0 = pgrid_ymin + 0.5 * pgrid_reg_y * pgrid_dy;

			/* the coordinates of a projected surface are converted to meters, from
			   the units of the output projection unless the surface has another
			   name for the same projection, possibly with other units */
			double pgrid_meters_per_unit = meters_per_unit;

			/* projected grids: the projection of the surface must map the center
			   of the area to the same place as the output projection (the same
			   projection may be named differently, e.g. UTM29N and EPSG:32629) */
			if (use_projection && strlen(pgrid_id) > 0 && strcmp(pgrid_id, projection_id) != 0) {
				void *pgrid_pjptr = NULL;
				int pgrid_error = MB_ERROR_NO_ERROR;
				bool same = false;
				double pgrid_factor = 1.0;
				char pgrid_units[MB_NAME_LENGTH] = "";
				if (mb_proj_units(verbose, pgrid_id, &pgrid_factor, pgrid_units, &pgrid_error) == MB_SUCCESS
						&& pgrid_factor > 0.0
						&& mb_proj_init(verbose, pgrid_id, &pgrid_pjptr, &pgrid_error) == MB_SUCCESS) {
					const double lon = 0.5 * (bounds[0] + bounds[1]);
					const double lat = 0.5 * (bounds[2] + bounds[3]);
					double x1, y1, x2, y2;
					mbgrid_proj_forward(verbose, pjptr, meters_per_unit, lon, lat, &x1, &y1, &pgrid_error);
					mbgrid_proj_forward(verbose, pgrid_pjptr, pgrid_factor, lon, lat, &x2, &y2, &pgrid_error);
					same = isfinite(x2) && isfinite(y2) && fabs(x1 - x2) < 1.0 && fabs(y1 - y2) < 1.0;
					mb_proj_free(verbose, &pgrid_pjptr, &pgrid_error);
				}
				if (same)
					pgrid_meters_per_unit = pgrid_factor;
				else
					fprintf(stderr, "\nWarning: the predicted surface %s is in projection %s, the output grid in %s;\n"
												 "the surface coordinates are used as if they were in %s\n",
									cube->prediction_file, pgrid_id, projection_id, projection_id);
			}
			if (use_projection) {
				pgrid_x0 *= pgrid_meters_per_unit;
				pgrid_y0 *= pgrid_meters_per_unit;
				pgrid_dx *= pgrid_meters_per_unit;
				pgrid_dy *= pgrid_meters_per_unit;
			}
			pred_depth = (float *)malloc(cube_nn * sizeof(float));
			if (pred_depth == NULL) {
				error = MB_ERROR_MEMORY_FAIL;
				MBGRID_CUBE_FAIL("allocating the CUBE predicted surface")
			}
			const double sign = datatype == MBGRID_DATA_TOPOGRAPHY ? -1.0 : 1.0;
			/* geographic grids: the surface may be in another datum than the output grid */
			void *pgrid_datum = NULL;
			mb_path pgrid_datum_id = "EPSG:4326";
			if (!use_projection && strlen(pgrid_id) > 0) {
				double pgrid_bnd[4] = {bounds[0], bounds[1], bounds[2], bounds[3]};
				int pgrid_error = MB_ERROR_NO_ERROR;
				if (mbgrid_datum_init(verbose, pgrid_id, bounds, &pgrid_datum, pgrid_datum_id, &pgrid_error) != MB_SUCCESS
						|| (pgrid_datum != NULL
								&& mb_proj_datum_bounds(verbose, pgrid_datum, true, pgrid_bnd, &pgrid_error) != MB_SUCCESS)) {
					fprintf(stderr, "\nThe coordinate system %s of the predicted surface %s cannot be used for the area of the grid\n",
									pgrid_id, cube->prediction_file);
					MBGRID_CUBE_QUIT
				}
			}
			if (!use_projection && strcmp(pgrid_datum_id, use_datum ? projection_id : "EPSG:4326") != 0) {
				for (int i = 0; i < gxdim; i++)
					for (int j = 0; j < gydim; j++) {
						double node_lon = wbnd[0] + i * dx;
						double node_lat = wbnd[2] + j * dy;
						int node_error = MB_ERROR_NO_ERROR;
						int node_status = MB_SUCCESS;
						if (use_datum)
							node_status = mb_proj_datum_inverse(verbose, pjptr, &node_lon, &node_lat, &node_error);
						if (node_status == MB_SUCCESS && pgrid_datum != NULL)
							node_status = mb_proj_datum_forward(verbose, pgrid_datum, &node_lon, &node_lat, &node_error);
						pred_depth[i * gydim + j] = (float)NO_DATA_FLAG;
						if (node_status == MB_SUCCESS)
							mb_cube_sample_grid(verbose, pgrid, pgrid_nx, pgrid_ny, pgrid_x0, pgrid_y0, pgrid_dx, pgrid_dy, pgrid_nodata,
																	sign, 1, 1, node_lon, node_lat, dx, dy, (float)NO_DATA_FLAG, &pred_depth[i * gydim + j],
																	&error);
					}
			}
			else
				mb_cube_sample_grid(verbose, pgrid, pgrid_nx, pgrid_ny, pgrid_x0, pgrid_y0, pgrid_dx, pgrid_dy, pgrid_nodata, sign,
														gxdim, gydim, wbnd[0], wbnd[2], dx, dy, (float)NO_DATA_FLAG, pred_depth, &error);
			if (pgrid_datum != NULL) {
				int pgrid_error = MB_ERROR_NO_ERROR;
				mb_proj_free(verbose, &pgrid_datum, &pgrid_error);
			}
			mb_freed(verbose, __FILE__, __LINE__, (void **)&pgrid, &error);
			if (mb_cube_apply_prediction(verbose, cube_ptr, cube, gxdim, gydim, pred_depth, (float)NO_DATA_FLAG, &npred,
			                             &error) != MB_SUCCESS)
				MBGRID_CUBE_FAIL("setting the CUBE predicted surface")
			fprintf(stderr, "\nPredicted surface set at %d of %d nodes\n", npred, gxdim * gydim);
			if (npred == 0)
				fprintf(stderr, "Warning: the predicted surface %s covers no node of the grid\n", cube->prediction_file);
			free(pred_depth);
			pred_depth = NULL;
		}

		/* soundings binned to their nearest node for a median predicted surface */
		if (cube->prediction == MB_CUBE_PREDICTION_MEDIAN &&
		    mb_cube_median_init(verbose, gxdim, gydim, cube_dx, cube_dy, cube->prediction_factor,
		                        cube->memory_limit * 1.0e9 - cube_memory, &cube_median, &error) != MB_SUCCESS)
			MBGRID_CUBE_FAIL("allocating the median predicted surface")

		/* read in data: with a median predicted surface, a first pass bins the soundings to
		   their nearest nodes. CUBE resolves overlapping swaths through its depth hypotheses,
		   so the swath overlap time check (-U) does not apply */
		bool weight_notice = false;
		for (int cube_pass = cube->prediction == MB_CUBE_PREDICTION_MEDIAN ? 0 : 1; cube_pass < 2; cube_pass++) {
			if (cube_pass == 0 && verbose >= 1)
				fprintf(stderr, "\nReading data for the median predicted surface...\n");
			ndata = 0;
			if (mb_datalist_open(verbose, &datalist, filelist, look_processed, &error) != MB_SUCCESS) {
				error = MB_ERROR_OPEN_FAIL;
				fprintf(stderr, "\nUnable to open data list file: %s\n", filelist);
				MBGRID_CUBE_QUIT
			}
			while (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath, &astatus, apath, dpath, &format, &file_weight, &error) == MB_SUCCESS) {
				ndatafile = 0;
				if (cube_pass == 1 && file_weight != 1.0 && !weight_notice && path[0] != '#') {
					fprintf(stderr, "\nNote: datalist weights are not used by CUBE gridding\n");
					weight_notice = true;
				}
				if (format > 0 && path[0] != '#') {
					if (pstatus == MB_PROCESSED_USE) strcpy(file, ppath); else strcpy(file, path);
					rformat = format;
					strcpy(rfile, file);
					status = mb_check_info(verbose, file, lonflip, bounds, &file_in_bounds, &error);
					if (status == MB_FAILURE) { file_in_bounds = true; status = MB_SUCCESS; error = MB_ERROR_NO_ERROR; }

					bool first = true;
					double dmin = 0.0, dmax = 0.0;
					if (file_in_bounds) {
						mb_get_fbt(verbose, rfile, &rformat, &error);
						if (mb_read_init_altnav(verbose, rfile, rformat, pings, lonflip, bounds, btime_i, etime_i, speedmin, timegap, astatus, apath, &mbio_ptr, &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS)
							MBGRID_CUBE_FAIL("returned from function <mb_read_init_altnav>")

						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlon, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathlat, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslon, &error);
						if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&sslat, &error);
						if (error != MB_ERROR_NO_ERROR) MBGRID_CUBE_FAIL("allocating data arrays")

						while (error <= MB_ERROR_NO_ERROR) {
							status = mb_read(verbose, mbio_ptr, &kind, &rpings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance, &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathlon, bathlat, ss, sslon, sslat, comment, &error);
							if (error == MB_ERROR_TIME_GAP) { error = MB_ERROR_NO_ERROR; status = MB_SUCCESS; }

							if (verbose >= 2) {
								fprintf(stderr, "\ndbg2  Ping read in program <%s>\n", THIS_MODULE_NAME);
								fprintf(stderr, "dbg2       kind:           %d\n", kind);
								fprintf(stderr, "dbg2       beams_bath:     %d\n", beams_bath);
								fprintf(stderr, "dbg2       sensordepth:    %f\n", sensordepth);
								fprintf(stderr, "dbg2       error:          %d\n", error);
								fprintf(stderr, "dbg2       status:         %d\n", status);
							}

							if (shift_mode == MBGRID_SHIFT_DATA) {
								navlon += shift_lon; navlat += shift_lat;
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib])) { bathlon[ib] += shift_lon; bathlat[ib] += shift_lat; }
							}

							if (error == MB_ERROR_NO_ERROR) {
								if (use_projection || use_datum) {
									for (ib = 0; ib < beams_bath; ib++)
										if (mb_beam_ok(beamflag[ib]))
											mbgrid_proj_forward(verbose, pjptr, meters_per_unit, bathlon[ib], bathlat[ib], &bathlon[ib], &bathlat[ib], &error);
								}
								/* offer the soundings to the CUBE grid in ping order */
								for (ib = 0; ib < beams_bath; ib++)
									if (mb_beam_ok(beamflag[ib])) {
										xx = use_projection ? bathlon[ib] - wbnd[0] : (bathlon[ib] - wbnd[0]) / mtodeglon;
										yy = use_projection ? bathlat[ib] - wbnd[2] : (bathlat[ib] - wbnd[2]) / mtodeglat;
										if (cube_pass == 0) {
											double bins_memory = 0.0;
											if (mb_cube_median_add(verbose, cube_median, xx, yy, bath[ib], &bins_memory, &error) != MB_SUCCESS) {
												if (cube_memory + bins_memory > cube->memory_limit * 1.0e9) {
													fprintf(stderr, "\nThe CUBE grid and the median predicted surface would need %.1f GB of memory, more than the\n"
													                "limit of %.1f GB set by --cube-memory-limit\n",
													        (cube_memory + bins_memory) / 1.0e9, cube->memory_limit);
													MBGRID_CUBE_QUIT
												}
												MBGRID_CUBE_FAIL("allocating the median predicted surface")
											}
											continue;
										}
										const double depth_reference = cube->depth_below_sonar ? bath[ib] - sensordepth : bath[ib];
										int nused = 0;
										if (mbgrid_cube_insert(verbose, cube_ptr, cube, cube_uncertainty_set, cube_tvu_a, cube_tvu_b,
										                       cube_thu_a, cube_thu_b, xx, yy, bath[ib], depth_reference, &nused, &error) != MB_SUCCESS) {
											if (error == MB_ERROR_MEMORY_FAIL)
												MBGRID_CUBE_FAIL("inserting data into the CUBE grid")
											/* soundings with invalid values are skipped */
											error = MB_ERROR_NO_ERROR;
											status = MB_SUCCESS;
										}
										else if (nused > 0) {
											ndata++; ndatafile++;
											if (first) { first = false; dmin = topofactor * bath[ib]; dmax = topofactor * bath[ib]; }
											else { dmin = MIN(topofactor * bath[ib], dmin); dmax = MAX(topofactor * bath[ib], dmax); }
										}
									}
							}
						}
						mb_close(verbose, &mbio_ptr, &error);
						status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
					}
					if (cube_pass == 1 && (verbose > 0 || file_in_bounds)) {
						if (astatus == MB_ALTNAV_USE)
							fprintf(stderr, "%d data points processed in %s (minmax: %f %f) using nav from %s\n", ndatafile, rfile, dmin, dmax, apath);
						else
							fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, rfile, dmin, dmax);
					}
					if (cube_pass == 1 && ndatafile > 0 && dfp != NULL) {
						if (pstatus == MB_PROCESSED_USE && astatus == MB_ALTNAV_USE)
							fprintf(dfp, "A:%s %d %f %s\n", path, format, file_weight, apath);
						else if (pstatus == MB_PROCESSED_USE)
							fprintf(dfp, "P:%s %d %f\n", path, format, file_weight);
						else
							fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
						fflush(dfp);
					}
				}
				/* lon, lat, value triples: the values are depths below the sea surface */
				else if (format == 0 && path[0] != '#') {
					if ((rfp = fopen(path, "r")) == NULL) {
						error = MB_ERROR_OPEN_FAIL;
						fprintf(stderr, "\nUnable to open lon,lat,value triples data path: %s\n", path);
						MBGRID_CUBE_QUIT
					}
					bool first = true;
					double dmin = 0.0, dmax = 0.0;
					while (fscanf(rfp, "%lf %lf %lf", &tlon, &tlat, &tvalue) == 3) {
						if (shift_mode == MBGRID_SHIFT_DATA) { tlon += shift_lon; tlat += shift_lat; }
						if (use_projection || use_datum)
							mbgrid_proj_forward(verbose, pjptr, meters_per_unit, tlon, tlat, &tlon, &tlat, &error);
						if (use_projection) {
							xx = tlon - wbnd[0];
							yy = tlat - wbnd[2];
						}
						else {
							xx = (tlon - wbnd[0]) / mtodeglon;
							yy = (tlat - wbnd[2]) / mtodeglat;
						}
						if (cube_pass == 0) {
							double bins_memory = 0.0;
							if (mb_cube_median_add(verbose, cube_median, xx, yy, tvalue, &bins_memory, &error) != MB_SUCCESS) {
								fclose(rfp);
								if (cube_memory + bins_memory > cube->memory_limit * 1.0e9) {
									fprintf(stderr, "\nThe CUBE grid and the median predicted surface would need %.1f GB of memory, more than the\n"
									                "limit of %.1f GB set by --cube-memory-limit\n",
									        (cube_memory + bins_memory) / 1.0e9, cube->memory_limit);
									MBGRID_CUBE_QUIT
								}
								MBGRID_CUBE_FAIL("allocating the median predicted surface")
							}
							continue;
						}
						int nused = 0;
						if (mbgrid_cube_insert(verbose, cube_ptr, cube, cube_uncertainty_set, cube_tvu_a, cube_tvu_b, cube_thu_a,
						                       cube_thu_b, xx, yy, tvalue, tvalue, &nused, &error) != MB_SUCCESS) {
							if (error == MB_ERROR_MEMORY_FAIL) {
								fclose(rfp);
								MBGRID_CUBE_FAIL("inserting data into the CUBE grid")
							}
							error = MB_ERROR_NO_ERROR;
						}
						else if (nused > 0) {
							ndata++; ndatafile++;
							if (first) { first = false; dmin = topofactor * tvalue; dmax = topofactor * tvalue; }
							else { dmin = MIN(topofactor * tvalue, dmin); dmax = MAX(topofactor * tvalue, dmax); }
						}
					}
					fclose(rfp);
					status = MB_SUCCESS; error = MB_ERROR_NO_ERROR;
					if (cube_pass == 1)
						fprintf(stderr, "%d data points processed in %s (minmax: %f %f)\n", ndatafile, path, dmin, dmax);
					if (cube_pass == 1 && ndatafile > 0 && dfp != NULL) {
						fprintf(dfp, "R:%s %d %f\n", path, format, file_weight);
						fflush(dfp);
					}
				}
			}
			if (datalist != NULL) mb_datalist_close(verbose, &datalist, &error);
			if (cube_pass == 1)
				fprintf(stderr, "\n%d total data points processed\n", ndata);

			/* median predicted surface: the lower median of the depths at each node; nodes
			   without soundings get no prediction */
			if (cube_pass == 0) {
				int nused = 0;
				pred_depth = (float *)malloc(cube_nn * sizeof(float));
				if (pred_depth == NULL) {
					error = MB_ERROR_MEMORY_FAIL;
					MBGRID_CUBE_FAIL("allocating the median predicted surface")
				}
				if (mb_cube_median_surface(verbose, cube_median, (float)NO_DATA_FLAG, pred_depth, &nused, &error) != MB_SUCCESS)
					MBGRID_CUBE_FAIL("making the median predicted surface")
				fprintf(stderr, "\n%d data points used for the median predicted surface\n", nused);
				mb_cube_median_deall(verbose, &cube_median, &error);
				if (mb_cube_apply_prediction(verbose, cube_ptr, cube, gxdim, gydim, pred_depth, (float)NO_DATA_FLAG, &npred,
				                             &error) != MB_SUCCESS)
					MBGRID_CUBE_FAIL("setting the CUBE predicted surface")
				fprintf(stderr, "\nPredicted surface set at %d of %d nodes\n", npred, gxdim * gydim);
				free(pred_depth);
				pred_depth = NULL;
			}
		}

		if (dfp != NULL) { fclose(dfp); dfp = NULL; }

		/* a predicted surface grid of the wrong sign for -A makes most soundings blunders and
		   reverses the slope correction */
		double pred_nsame = 0.0;
		double pred_nopposite = 0.0;
		if (cube->prediction == MB_CUBE_PREDICTION_FILE &&
		    mb_cube_prediction_sign(verbose, cube_ptr, &pred_nsame, &pred_nopposite, &error) != MB_SUCCESS) {
			fprintf(stderr, "\nThe predicted surface %s has the opposite sign to %.0f of the %.0f soundings compared with it:\n"
			                "with -A%d its values must be %s\n",
			        cube->prediction_file, pred_nopposite, pred_nsame + pred_nopposite, datatype,
			        datatype == MBGRID_DATA_TOPOGRAPHY ? "heights, positive up" : "depths, positive down");
			MBGRID_CUBE_QUIT
		}

		/* feed the queued soundings to the estimators and select one hypothesis per node */
		if (verbose >= 1) fprintf(stderr, "\nMaking raw grid...\n");
		if (mb_cube_flush(verbose, cube_ptr, &error) != MB_SUCCESS ||
		    mb_cube_extract(verbose, cube_ptr, (float)clipvalue, cube_depth, cube_unct, cube_nhyp, cube_ratio, cnt,
		                    &error) != MB_SUCCESS)
			MBGRID_CUBE_FAIL("extracting the CUBE grid")
		mb_cube_deall(verbose, &cube_ptr, &error);
#undef MBGRID_CUBE_FAIL
#undef MBGRID_CUBE_QUIT

		/* CUBE's grid has mbgrid's own column-major layout, kgrid = i * gydim + j */
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (cnt[kgrid] > 0) {
					grid[kgrid] = topofactor * cube_depth[kgrid];
					sigma[kgrid] = fabs(topofactor) * cube_unct[kgrid];
					nbinset++;
				}
				else {
					grid[kgrid] = clipvalue; sigma[kgrid] = 0.0;
					cube_ratio[kgrid] = 0.0f; cube_nhyp[kgrid] = 0.0f;
				}
			}
		free(cube_depth); free(cube_unct);
	}
/* -------------------------------------------------------------------------- */
	/* if clip set do smooth interpolation */
	if (clipmode != MBGRID_INTERP_NONE && clip > 0 && nbinset > 0) {
		/* set up data vector, counting in long long as the count may not fit in an int */
		long long npoints = setborder ? 2LL * gxdim + 2LL * gydim - 2 : 8;
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (grid[kgrid] < clipvalue)
					npoints++;
			}
		if (npoints > MBGRID_ZGRID_POINTS_MAX) {
			fprintf(stderr, "\nToo many points for the spline interpolation (-C): %lld\n", npoints);
			fprintf(stderr, "The spline interpolation takes at most %d points (filled cells and border points);\n"
										 "use larger cells or leave out -C\n", MBGRID_ZGRID_POINTS_MAX);
			fprintf(stderr, "\nProgram <%s> Terminated\n", THIS_MODULE_NAME);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		ndata = (int)npoints;

#ifdef USESURFACE
		status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&sxdata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&sydata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&szdata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(float), (void **)&sgrid, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating interpolation work arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)sgrid, 0, gxdim * gydim * sizeof(float));
		memset((char *)sxdata, 0, ndata * sizeof(float));
		memset((char *)sydata, 0, ndata * sizeof(float));
		memset((char *)szdata, 0, ndata * sizeof(float));

		ndata = 0;
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (grid[kgrid] < clipvalue) {
					sxdata[ndata] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sydata[ndata] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					szdata[ndata] = (float)grid[kgrid];
					ndata++;
				}
			}

		if (setborder) {
			for (int i = 0; i < gxdim; i++) {
				int j = 0;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sxdata[ndata] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sydata[ndata] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					szdata[ndata] = (float)border;
					ndata++;
				}
				j = gydim - 1;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sxdata[ndata] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sydata[ndata] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					szdata[ndata] = (float)border;
					ndata++;
				}
			}
			for (int j = 1; j < gydim - 1; j++) {
				int i = 0;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sxdata[ndata] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sydata[ndata] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					szdata[ndata] = (float)border;
					ndata++;
				}
				i = gxdim - 1;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sxdata[ndata] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sydata[ndata] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					szdata[ndata] = (float)border;
					ndata++;
				}
			}
		}

		fprintf(stderr, "\nDoing Surface spline interpolation with %d data points...\n", ndata);
		mb_surface(verbose, ndata, sxdata, sydata, szdata, (float)(gbnd[0] - bdata_origin_x), (float)(gbnd[1] - bdata_origin_x), (float)(gbnd[2] - bdata_origin_y), (float)(gbnd[3] - bdata_origin_y), dx, dy, tension, sgrid);
#else
		status = mb_mallocd(verbose, __FILE__, __LINE__, 3 * ndata * sizeof(float), (void **)&sdata, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(float), (void **)&sgrid, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(float), (void **)&work1, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, ndata * sizeof(int), (void **)&work2, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, (gxdim + gydim) * sizeof(bool), (void **)&work3, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating interpolation work arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)sgrid, 0, gxdim * gydim * sizeof(float));
		memset((char *)sdata, 0, 3 * ndata * sizeof(float));
		memset((char *)work1, 0, ndata * sizeof(float));
		memset((char *)work2, 0, ndata * sizeof(int));
		memset((char *)work3, 0, (gxdim + gydim) * sizeof(bool));

		ndata = 0;
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
				if (grid[kgrid] < clipvalue) {
					sdata[ndata++] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sdata[ndata++] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					sdata[ndata++] = (float)grid[kgrid];
				}
			}

		if (setborder) {
			for (int i = 0; i < gxdim; i++) {
				int j = 0;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sdata[ndata++] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sdata[ndata++] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					sdata[ndata++] = (float)border;
				}
				j = gydim - 1;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sdata[ndata++] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sdata[ndata++] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					sdata[ndata++] = (float)border;
				}
			}
			for (int j = 1; j < gydim - 1; j++) {
				int i = 0;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sdata[ndata++] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sdata[ndata++] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					sdata[ndata++] = (float)border;
				}
				i = gxdim - 1;
				kgrid = i * gydim + j;
				if (grid[kgrid] >= clipvalue) {
					sdata[ndata++] = (float)(wbnd[0] + dx * i - bdata_origin_x);
					sdata[ndata++] = (float)(wbnd[2] + dy * j - bdata_origin_y);
					sdata[ndata++] = (float)border;
				}
			}
		}
		ndata = ndata / 3;

		{
			float cay = (float)tension;
			float xmin = (float)(wbnd[0] - 0.5 * dx - bdata_origin_x);
			float ymin = (float)(wbnd[2] - 0.5 * dy - bdata_origin_y);
			float ddx = (float)dx;
			float ddy = (float)dy;
			fprintf(stderr, "\nDoing Zgrid spline interpolation with %d data points...\n", ndata);
			if (clipmode == MBGRID_INTERP_ALL) clip = MAX(gxdim, gydim);
			mb_zgrid(sgrid, &gxdim, &gydim, &xmin, &ymin, &ddx, &ddy, sdata, &ndata, work1, work2, work3, &cay, &clip);
		}
#endif

		if (clipmode == MBGRID_INTERP_GAP)
			fprintf(stderr, "Applying spline interpolation to fill gaps of %d cells or less...\n", clip);
		else if (clipmode == MBGRID_INTERP_NEAR)
			fprintf(stderr, "Applying spline interpolation to fill %d cells from data...\n", clip);
		else if (clipmode == MBGRID_INTERP_ALL)
			fprintf(stderr, "Applying spline interpolation to fill all undefined cells in the grid...\n");

		bool *smask = NULL;
		if (mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(bool), (void **)&smask, &error) != MB_SUCCESS) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating interpolation work arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)smask, 0, (gxdim + gydim) * sizeof(bool));

		const float zflag = 5.0e34f;
		if (clipmode == MBGRID_INTERP_GAP) {
			for (int i = 0; i < gxdim; i++)
				for (int j = 0; j < gydim; j++) {
					kgrid = i * gydim + j;
#ifdef USESURFACE
					kint = i + (gydim - j - 1) * gxdim;
#else
					kint = i + j * gxdim;
#endif
					smask[kgrid] = false;
					if (grid[kgrid] >= clipvalue && sgrid[kint] < zflag) {
						int dmask[9];
						for (int ii = 0; ii < 9; ii++) dmask[ii] = false;

						for (int ir = 0; ir <= clip && smask[kgrid] == false; ir++) {
							const int i1 = MAX(0, i - ir);
							const int i2 = MIN(gxdim - 1, i + ir);
							const int j1 = MAX(0, j - ir);
							const int j2 = MIN(gydim - 1, j + ir);

							int jj = j1;
							for (int ii = i1; ii <= i2 && smask[kgrid] == false; ii++) {
								if (grid[ii * gydim + jj] < clipvalue) {
									const double r = sqrt((double)((ii - i) * (ii - i) + (jj - j) * (jj - j)));
									const int iii = (int)rint((ii - i) / r + 1);
									const int jjj = (int)rint((jj - j) / r + 1);
									const int kkk = iii * 3 + jjj;
									dmask[kkk] = true;
									if ((dmask[0] && dmask[8]) || (dmask[3] && dmask[5]) || (dmask[6] && dmask[2]) || (dmask[1] && dmask[7]))
										smask[kgrid] = true;
								}
							}

							jj = j2;
							for (int ii = i1; ii <= i2 && smask[kgrid] == false; ii++) {
								if (grid[ii * gydim + jj] < clipvalue) {
									const double r = sqrt((double)((ii - i) * (ii - i) + (jj - j) * (jj - j)));
									const int iii = (int)rint((ii - i) / r + 1);
									const int jjj = (int)rint((jj - j) / r + 1);
									const int kkk = iii * 3 + jjj;
									dmask[kkk] = true;
									if ((dmask[0] && dmask[8]) || (dmask[3] && dmask[5]) || (dmask[6] && dmask[2]) || (dmask[1] && dmask[7]))
										smask[kgrid] = true;
								}
							}

							int ii_l = i1;
							for (jj = j1; jj <= j2 && smask[kgrid] == false; jj++) {
								if (grid[ii_l * gydim + jj] < clipvalue) {
									const double r = sqrt((double)((ii_l - i) * (ii_l - i) + (jj - j) * (jj - j)));
									const int iii = (int)rint((ii_l - i) / r + 1);
									const int jjj = (int)rint((jj - j) / r + 1);
									const int kkk = iii * 3 + jjj;
									dmask[kkk] = true;
									if ((dmask[0] && dmask[8]) || (dmask[3] && dmask[5]) || (dmask[6] && dmask[2]) || (dmask[1] && dmask[7]))
										smask[kgrid] = true;
								}
							}

							ii_l = i2;
							for (jj = j1; jj <= j2 && smask[kgrid] == false; jj++) {
								if (grid[ii_l * gydim + jj] < clipvalue) {
									const double r = sqrt((double)((ii_l - i) * (ii_l - i) + (jj - j) * (jj - j)));
									const int iii = (int)rint((ii_l - i) / r + 1);
									const int jjj = (int)rint((jj - j) / r + 1);
									const int kkk = iii * 3 + jjj;
									dmask[kkk] = true;
									if ((dmask[0] && dmask[8]) || (dmask[3] && dmask[5]) || (dmask[6] && dmask[2]) || (dmask[1] && dmask[7]))
										smask[kgrid] = true;
								}
							}
						}
					}
				}
			for (int i = 0; i < gxdim; i++)
				for (int j = 0; j < gydim; j++) {
					kgrid = i * gydim + j;
#ifdef USESURFACE
					kint = i + (gydim - j - 1) * gxdim;
#else
					kint = i + j * gxdim;
#endif
					if (smask[kgrid] == true) {
						grid[kgrid] = sgrid[kint];
						nbinspline++;
					}
				}
		} else if (clipmode == MBGRID_INTERP_NEAR) {
			for (int i = 0; i < gxdim; i++)
				for (int j = 0; j < gydim; j++) {
					kgrid = i * gydim + j;
#ifdef USESURFACE
					kint = i + (gydim - j - 1) * gxdim;
#else
					kint = i + j * gxdim;
#endif
					smask[kgrid] = false;
					if (grid[kgrid] >= clipvalue && sgrid[kint] < zflag) {
						for (int ir = 0; ir <= clip && smask[kgrid] == false; ir++) {
							const int i1 = MAX(0, i - ir);
							const int i2 = MIN(gxdim - 1, i + ir);
							const int j1 = MAX(0, j - ir);
							const int j2 = MIN(gydim - 1, j + ir);
							int jj = j1;
							for (int ii = i1; ii <= i2 && smask[kgrid] == false; ii++)
								if (grid[ii * gydim + jj] < clipvalue) smask[kgrid] = true;
							jj = j2;
							for (int ii = i1; ii <= i2 && smask[kgrid] == false; ii++)
								if (grid[ii * gydim + jj] < clipvalue) smask[kgrid] = true;
							int ii_l = i1;
							for (jj = j1; jj <= j2 && smask[kgrid] == false; jj++)
								if (grid[ii_l * gydim + jj] < clipvalue) smask[kgrid] = true;
							ii_l = i2;
							for (jj = j1; jj <= j2 && smask[kgrid] == false; jj++)
								if (grid[ii_l * gydim + jj] < clipvalue) smask[kgrid] = true;
						}
					}
				}
			for (int i = 0; i < gxdim; i++)
				for (int j = 0; j < gydim; j++) {
					kgrid = i * gydim + j;
#ifdef USESURFACE
					kint = i + (gydim - j - 1) * gxdim;
#else
					kint = i + j * gxdim;
#endif
					if (smask[kgrid] == true) { grid[kgrid] = sgrid[kint]; nbinspline++; }
				}
		} else {
			for (int i = 0; i < gxdim; i++)
				for (int j = 0; j < gydim; j++) {
					kgrid = i * gydim + j;
#ifdef USESURFACE
					kint = i + (gydim - j - 1) * gxdim;
#else
					kint = i + j * gxdim;
#endif
					if (grid[kgrid] >= clipvalue && sgrid[kint] < zflag) { grid[kgrid] = sgrid[kint]; nbinspline++; }
				}
		}

#ifdef USESURFACE
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sxdata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sydata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&szdata, &error);
#else
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sdata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work1, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work2, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work3, &error);
#endif
		mb_freed(verbose, __FILE__, __LINE__, (void **)&smask, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sgrid, &error);
	}
/* -------------------------------------------------------------------------- */
	/* if grdrasterid set and background data previously read in, interpolate onto internal grid */
	if (grdrasterid != 0 && nbackground > 0) {

#ifdef USESURFACE
		status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(float), (void **)&sgrid, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating background data array:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)sgrid, 0, gxdim * gydim * sizeof(float));
#else
		status = mb_mallocd(verbose, __FILE__, __LINE__, gxdim * gydim * sizeof(float), (void **)&sgrid, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, nbackground * sizeof(float), (void **)&work1, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, nbackground * sizeof(int), (void **)&work2, &error);
		if (status == MB_SUCCESS) status = mb_mallocd(verbose, __FILE__, __LINE__, (gxdim + gydim) * sizeof(int), (void **)&work3, &error);
		if (error != MB_ERROR_NO_ERROR) {
			mb_error(verbose, MB_ERROR_MEMORY_FAIL, &message);
			fprintf(stderr, "\nMBIO Error allocating background interpolation work arrays:\n%s\n", message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
		memset((char *)sgrid, 0, gxdim * gydim * sizeof(float));
		memset((char *)work1, 0, nbackground * sizeof(float));
		memset((char *)work2, 0, nbackground * sizeof(int));
		memset((char *)work3, 0, (gxdim + gydim) * sizeof(int));
#endif

		fprintf(stderr, "\nDoing spline interpolation with %d background points...\n", nbackground);
#ifdef USESURFACE
		mb_surface(verbose, nbackground, bxdata, bydata, bzdata, (float)(wbnd[0] - bdata_origin_x), (float)(wbnd[1] - bdata_origin_x), (float)(wbnd[2] - bdata_origin_y), (float)(wbnd[3] - bdata_origin_y), dx, dy, tension, sgrid);
#else
		{
			float cay = (float)tension;
			float xmin = (float)(wbnd[0] - 0.5 * dx - bdata_origin_x);
			float ymin = (float)(wbnd[2] - 0.5 * dy - bdata_origin_y);
			float ddx = (float)dx;
			float ddy = (float)dy;
			clip = MAX(gxdim, gydim);
			fprintf(stderr, "\nDoing Zgrid spline interpolation with %d background points...\n", nbackground);
			mb_zgrid(sgrid, &gxdim, &gydim, &xmin, &ymin, &ddx, &ddy, bdata, &nbackground, work1, work2, work3, &cay, &clip);
		}
#endif

		const float zflag = 5.0e34f;
		for (int i = 0; i < gxdim; i++)
			for (int j = 0; j < gydim; j++) {
				kgrid = i * gydim + j;
#ifdef USESURFACE
				kint = i + (gydim - j - 1) * gxdim;
#else
				kint = i + j * gxdim;
#endif
				if (grid[kgrid] >= clipvalue && sgrid[kint] < zflag) {
					grid[kgrid] = sgrid[kint];
					nbinbackground++;
				}
			}
#ifdef USESURFACE
		mb_freed(verbose, __FILE__, __LINE__, (void **)&bxdata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&bydata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&bzdata, &error);
#else
		mb_freed(verbose, __FILE__, __LINE__, (void **)&bdata, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work1, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work2, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&work3, &error);
#endif
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sgrid, &error);
	}
/* -------------------------------------------------------------------------- */

	/* get min max of data */
	zclip = clipvalue;
	zmin = zclip;
	zmax = zclip;
	for (int i = 0; i < gxdim; i++)
		for (int j = 0; j < gydim; j++) {
			kgrid = i * gydim + j;
			if (zmin == zclip && grid[kgrid] < zclip) zmin = grid[kgrid];
			if (zmax == zclip && grid[kgrid] < zclip) zmax = grid[kgrid];
			if (grid[kgrid] < zmin && grid[kgrid] < zclip) zmin = grid[kgrid];
			if (grid[kgrid] > zmax && grid[kgrid] < zclip) zmax = grid[kgrid];
		}
	if (zmin == zclip) zmin = 0.0;
	if (zmax == zclip) zmax = 0.0;

	nmax = 0;
	for (int i = 0; i < gxdim; i++)
		for (int j = 0; j < gydim; j++) {
			kgrid = i * gydim + j;
			if (cnt[kgrid] > nmax) nmax = cnt[kgrid];
		}

	smin = 0.0;
	smax = 0.0;
	for (int i = 0; i < gxdim; i++)
		for (int j = 0; j < gydim; j++) {
			kgrid = i * gydim + j;
			if (smin == 0.0 && cnt[kgrid] > 0) smin = sigma[kgrid];
			if (smax == 0.0 && cnt[kgrid] > 0) smax = sigma[kgrid];
			if (sigma[kgrid] < smin && cnt[kgrid] > 0) smin = sigma[kgrid];
			if (sigma[kgrid] > smax && cnt[kgrid] > 0) smax = sigma[kgrid];
		}
	nbinzero = gxdim * gydim - nbinset - nbinspline - nbinbackground;
	fprintf(stderr, "\nTotal number of bins:            %d\n", gxdim * gydim);
	fprintf(stderr, "Bins set using data:             %d\n", nbinset);
	fprintf(stderr, "Bins set using interpolation:    %d\n", nbinspline);
	fprintf(stderr, "Bins set using background:       %d\n", nbinbackground);
	fprintf(stderr, "Bins not set:                    %d\n", nbinzero);
	fprintf(stderr, "Maximum number of data in a bin: %d\n", nmax);
	fprintf(stderr, "Minimum value: %10.2f   Maximum value: %10.2f\n", zmin, zmax);
	fprintf(stderr, "Minimum sigma: %10.5f   Maximum sigma: %10.5f\n", smin, smax);

	/* Apply shift to the output grid bounds if specified */
	if (shift_mode == MBGRID_SHIFT_BOUNDS && use_projection) {
		gbnd[0] += shift_x; gbnd[1] += shift_x;
		gbnd[2] += shift_y; gbnd[3] += shift_y;
	} else if (shift_mode == MBGRID_SHIFT_BOUNDS) {
		gbnd[0] += shift_x * mtodeglon; gbnd[1] += shift_x * mtodeglon;
		gbnd[2] += shift_y * mtodeglat; gbnd[3] += shift_y * mtodeglat;
	}

	/* convert projected bounds and cell sizes from meters to the units of the projection */
	if (use_projection) {
		for (int i = 0; i < 4; i++)
			gbnd[i] /= meters_per_unit;
		dx /= meters_per_unit;
		dy /= meters_per_unit;
	}

	/* write first output file */
	if (verbose > 0) fprintf(stderr, "\nOutputting results...\n");
	for (int i = 0; i < xdim; i++)
		for (int j = 0; j < ydim; j++) {
			kgrid = (i + offx) * gydim + (j + offy);
			kout = i * ydim + j;
			output[kout] = (float)grid[kgrid];
			if (gridkind != MBGRID_ASCII && gridkind != MBGRID_ARCASCII && grid[kgrid] >= clipvalue)
				output[kout] = outclipvalue;
		}

	if (gridkind == MBGRID_ASCII) {
		strcpy(ofile, fileroot); strcat(ofile, ".asc");
		status = write_ascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
	} else if (gridkind == MBGRID_ARCASCII) {
		strcpy(ofile, fileroot); strcat(ofile, ".asc");
		status = write_arcascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, outclipvalue, &error);
	} else if (gridkind == MBGRID_OLDGRD) {
		strcpy(ofile, fileroot); strcat(ofile, ".grd1");
		status = write_oldgrd(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
	} else if (gridkind == MBGRID_CDFGRD) {
		strcpy(ofile, fileroot); strcat(ofile, ".grd");
		status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], zmin, zmax, dx, dy, xlabel, ylabel, zlabel, title, projection_id, hist_argc, hist_argv, &error);
	} else if (gridkind == MBGRID_GMTGRD) {
		snprintf(ofile, sizeof(ofile), "%s.grd%s", fileroot, gridkindstring);
		status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], zmin, zmax, dx, dy, xlabel, ylabel, zlabel, title, projection_id, hist_argc, hist_argv, &error);
	}

	if (status != MB_SUCCESS) {
		mb_error(verbose, error, &message);
		fprintf(stderr, "\nError writing output file: %s\n%s\n", ofile, message);
		mb_memory_clear(verbose, &memclear_error);
		Return(GMT_RUNTIME_ERROR);
	}

	/* write density + sigma grids if requested */
	if (more) {
		for (int i = 0; i < xdim; i++)
			for (int j = 0; j < ydim; j++) {
				kgrid = (i + offx) * gydim + (j + offy);
				kout = i * ydim + j;
				output[kout] = (float)cnt[kgrid];
				if (output[kout] < 0.0) output[kout] = 0.0;
				if (gridkind != MBGRID_ASCII && gridkind != MBGRID_ARCASCII && cnt[kgrid] <= 0) output[kout] = outclipvalue;
			}
		if (gridkind == MBGRID_ASCII) {
			strcpy(ofile, fileroot); strcat(ofile, "_num.asc");
			status = write_ascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
		} else if (gridkind == MBGRID_ARCASCII) {
			strcpy(ofile, fileroot); strcat(ofile, "_num.asc");
			status = write_arcascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, outclipvalue, &error);
		} else if (gridkind == MBGRID_OLDGRD) {
			strcpy(ofile, fileroot); strcat(ofile, "_num.grd1");
			status = write_oldgrd(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
		} else if (gridkind == MBGRID_CDFGRD) {
			strcpy(ofile, fileroot); strcat(ofile, "_num.grd");
			status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], zmin, zmax, dx, dy, xlabel, ylabel, zlabel, title, projection_id, hist_argc, hist_argv, &error);
		} else if (gridkind == MBGRID_GMTGRD) {
			snprintf(ofile, sizeof(ofile), "%s_num.grd%s", fileroot, gridkindstring);
			status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], zmin, zmax, dx, dy, xlabel, ylabel, zlabel, title, projection_id, hist_argc, hist_argv, &error);
		}
		if (status != MB_SUCCESS) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nError writing output file: %s\n%s\n", ofile, message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}

		for (int i = 0; i < xdim; i++)
			for (int j = 0; j < ydim; j++) {
				kgrid = (i + offx) * gydim + (j + offy);
				kout = i * ydim + j;
				output[kout] = (float)sigma[kgrid];
				if (output[kout] < 0.0) output[kout] = 0.0;
				if (gridkind != MBGRID_ASCII && gridkind != MBGRID_ARCASCII && cnt[kgrid] <= 0) output[kout] = outclipvalue;
			}
		if (gridkind == MBGRID_ASCII) {
			strcpy(ofile, fileroot); strcat(ofile, "_sd.asc");
			status = write_ascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
		} else if (gridkind == MBGRID_ARCASCII) {
			strcpy(ofile, fileroot); strcat(ofile, "_sd.asc");
			status = write_arcascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, outclipvalue, &error);
		} else if (gridkind == MBGRID_OLDGRD) {
			strcpy(ofile, fileroot); strcat(ofile, "_sd.grd1");
			status = write_oldgrd(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
		} else if (gridkind == MBGRID_CDFGRD) {
			strcpy(ofile, fileroot); strcat(ofile, "_sd.grd");
			status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], zmin, zmax, dx, dy, xlabel, ylabel, zlabel, title, projection_id, hist_argc, hist_argv, &error);
		} else if (gridkind == MBGRID_GMTGRD) {
			snprintf(ofile, sizeof(ofile), "%s_sd.grd%s", fileroot, gridkindstring);
			status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], zmin, zmax, dx, dy, xlabel, ylabel, zlabel, title, projection_id, hist_argc, hist_argv, &error);
		}
		if (status != MB_SUCCESS) {
			mb_error(verbose, error, &message);
			fprintf(stderr, "\nError writing output file: %s\n%s\n", ofile, message);
			mb_memory_clear(verbose, &memclear_error);
			Return(GMT_RUNTIME_ERROR);
		}
	}

	/* write CUBE's fourth and fifth output files: the number of depth hypotheses and the
	   hypothesis strength ratio of every node set from data */
	if (more && grid_mode == MBGRID_CUBE && cube_nhyp != NULL && cube_ratio != NULL) {
		const char *cube_suffix[2] = {"_hyp", "_ratio"};
		const char *cube_label[2] = {"Number of CUBE Hypotheses", "CUBE Hypothesis Strength"};
		const float *cube_values[2] = {cube_nhyp, cube_ratio};
		for (int g = 0; g < 2; g++) {
			double vmin = 0.0, vmax = 0.0;
			bool vfirst = true;
			for (int i = 0; i < xdim; i++)
				for (int j = 0; j < ydim; j++) {
					kgrid = (i + offx) * gydim + (j + offy);
					kout = i * ydim + j;
					output[kout] = cube_values[g][kgrid];
					if (cnt[kgrid] <= 0) {
						if (gridkind != MBGRID_ASCII && gridkind != MBGRID_ARCASCII) output[kout] = outclipvalue;
					}
					else if (vfirst) { vmin = vmax = output[kout]; vfirst = false; }
					else { vmin = MIN(vmin, (double)output[kout]); vmax = MAX(vmax, (double)output[kout]); }
				}
			if (gridkind == MBGRID_ASCII) {
				snprintf(ofile, sizeof(ofile), "%s%s.asc", fileroot, cube_suffix[g]);
				status = write_ascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
			} else if (gridkind == MBGRID_ARCASCII) {
				snprintf(ofile, sizeof(ofile), "%s%s.asc", fileroot, cube_suffix[g]);
				status = write_arcascii(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, outclipvalue, &error);
			} else if (gridkind == MBGRID_OLDGRD) {
				snprintf(ofile, sizeof(ofile), "%s%s.grd1", fileroot, cube_suffix[g]);
				status = write_oldgrd(verbose, ofile, output, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], dx, dy, &error);
			} else if (gridkind == MBGRID_CDFGRD) {
				snprintf(ofile, sizeof(ofile), "%s%s.grd", fileroot, cube_suffix[g]);
				status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], vmin, vmax, dx, dy, xlabel, ylabel, cube_label[g], title, projection_id, hist_argc, hist_argv, &error);
			} else if (gridkind == MBGRID_GMTGRD) {
				snprintf(ofile, sizeof(ofile), "%s%s.grd%s", fileroot, cube_suffix[g], gridkindstring);
				status = mb_write_gmt_grd(verbose, ofile, output, outclipvalue, xdim, ydim, gbnd[0], gbnd[1], gbnd[2], gbnd[3], vmin, vmax, dx, dy, xlabel, ylabel, cube_label[g], title, projection_id, hist_argc, hist_argv, &error);
			}
			if (status != MB_SUCCESS) {
				mb_error(verbose, error, &message);
				fprintf(stderr, "\nError writing output file: %s\n%s\n", ofile, message);
				free(cube_ratio); free(cube_nhyp);
				mb_memory_clear(verbose, &memclear_error);
				Return(GMT_RUNTIME_ERROR);
			}
		}
	}
	free(cube_ratio);
	free(cube_nhyp);
	cube_ratio = cube_nhyp = NULL;

	/* deallocate arrays */
	mb_freed(verbose, __FILE__, __LINE__, (void **)&grid, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&norm, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&num, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&cnt, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&sigma, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&firsttime, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&output, &error);
	if (minormax) mb_freed(verbose, __FILE__, __LINE__, (void **)&minormax, &error);

	if (use_projection || use_datum) mb_proj_free(verbose, &pjptr, &error);

	/* run mbm_grdplot */
	if (gridkind == MBGRID_GMTGRD) {
		strcpy(ofile, fileroot); strcat(ofile, ".grd");
		if (datatype == MBGRID_DATA_BATHYMETRY) {
			snprintf(grdarg, sizeof(grdarg), "%s%s", ofile, gridkindstring);
			snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -G1 -C -D -V -L\"File %s - %s:%s\"", shell_word(grdarg, qpath, sizeof(qpath)), ofile, title, zlabel);
		} else if (datatype == MBGRID_DATA_TOPOGRAPHY) {
			snprintf(grdarg, sizeof(grdarg), "%s%s", ofile, gridkindstring);
			snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -G1 -C -V -L\"File %s - %s:%s\"", shell_word(grdarg, qpath, sizeof(qpath)), ofile, title, zlabel);
		} else {
			snprintf(grdarg, sizeof(grdarg), "%s%s", ofile, gridkindstring);
			snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -G1 -W1/4 -S -D -V -L\"File %s - %s:%s\"", shell_word(grdarg, qpath, sizeof(qpath)), ofile, title, zlabel);
		}
		if (verbose) fprintf(stderr, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
		plot_status = system(plot_cmd);
		if (plot_status == -1)
			fprintf(stderr, "\nError executing mbm_grdplot on output file %s\n", ofile);
	}
	if (more && gridkind == MBGRID_GMTGRD) {
		strcpy(ofile, fileroot); strcat(ofile, "_num.grd");
		snprintf(grdarg, sizeof(grdarg), "%s%s", ofile, gridkindstring);
		snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -G1 -W1/2 -V -L\"File %s - %s:%s\"", shell_word(grdarg, qpath, sizeof(qpath)), ofile, title, nlabel);
		if (verbose) fprintf(stderr, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
		plot_status = system(plot_cmd);
		if (plot_status == -1)
			fprintf(stderr, "\nError executing mbm_grdplot on output file grd_%s\n", fileroot);

		strcpy(ofile, fileroot); strcat(ofile, "_sd.grd");
		snprintf(grdarg, sizeof(grdarg), "%s%s", ofile, gridkindstring);
		snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -G1 -W1/2 -V -L\"File %s - %s:%s\"", shell_word(grdarg, qpath, sizeof(qpath)), ofile, title, sdlabel);
		if (verbose) fprintf(stderr, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
		plot_status = system(plot_cmd);
		if (plot_status == -1)
			fprintf(stderr, "\nError executing mbm_grdplot on output file grd_%s\n", fileroot);
	}
	if (more && gridkind == MBGRID_GMTGRD && grid_mode == MBGRID_CUBE) {
		const char *cube_suffix[2] = {"_hyp", "_ratio"};
		const char *cube_label[2] = {"Number of CUBE Hypotheses", "CUBE Hypothesis Strength"};
		for (int g = 0; g < 2; g++) {
			snprintf(ofile, sizeof(ofile), "%s%s.grd", fileroot, cube_suffix[g]);
			snprintf(grdarg, sizeof(grdarg), "%s%s", ofile, gridkindstring);
			snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -G1 -W1/2 -V -L\"File %s - %s:%s\"", shell_word(grdarg, qpath, sizeof(qpath)), ofile, title, cube_label[g]);
			if (verbose) fprintf(stderr, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
			plot_status = system(plot_cmd);
			if (plot_status == -1)
				fprintf(stderr, "\nError executing mbm_grdplot on output file %s\n", ofile);
		}
	}

	if (verbose > 0) fprintf(stderr, "\nDone.\n\n");

	if (verbose >= 4)
		status = mb_memory_list(verbose, &error);

	if (verbose >= 2) {
		fprintf(stderr, "\ndbg2  Program <%s> completed\n", THIS_MODULE_NAME);
		fprintf(stderr, "dbg2  Ending status:\n");
		fprintf(stderr, "dbg2       status:  %d\n", status);
	}

	if (error > MB_ERROR_NO_ERROR && error != MB_ERROR_EOF) {
		mb_error(verbose, error, &message);
		GMT_Report(API, GMT_MSG_ERROR, "%s\n", message);
		Return(GMT_RUNTIME_ERROR);
	}
	Return(GMT_NOERROR);
}
/*--------------------------------------------------------------------*/
