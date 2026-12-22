/*--------------------------------------------------------------------
 *    The MB-system:	mbbackangle.c	1/6/95
 *
 *    Copyright (c) 1995-2025 by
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
 * MBBACKANGLE reads a swath sonar data file and generates a table
 * of the average amplitude or sidescan values as a function of
 * the grazing angle with the seafloor. If bathymetry is
 * not available,  the seafloor is assumed to be flat. The takeoff
 * angle for each beam or pixel arrival is projected to the seafloor;
 * no raytracing is done.
 * The results are dumped to stdout.
 *
 * Author:	D. W. Caress
 * Date:	January 6, 1995
 *
 * GMT-module rewrite of mbbackangle.cc: wrapped as GMT_mbbackangle entry
 * so it can be invoked from the GMT API (Julia FFI / Matlab MEX).
 */

#define THIS_MODULE_NAME		"mbbackangle"
#define THIS_MODULE_LIB			"mbsystem"
#define THIS_MODULE_PURPOSE		"Generate amplitude / sidescan vs grazing angle correction tables from swath sonar data"
/* Primary input is the swath file or datalist given with -I; writes .aga/.sga tables; -T is an optional topography grid. */
#define THIS_MODULE_KEYS		"ID{,TG(,>D}"	/* >D}: the -D dump through the GMT API */
#define THIS_MODULE_NEEDS		""
#define THIS_MODULE_OPTIONS		"->V"	/* -R is the program's reference angle, -h its help */

#include "gmt_dev.h"
#include "mb_gmt_compat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "mb_aux.h"
#include "mb_define.h"
#include "mb_format.h"
#include "mb_io.h"
#include "mb_process.h"
#include "mb_status.h"
#include "mb_gmt_text.h"

/* One shell word for system() or popen(): the text quoted, or the text itself
   if it cannot be quoted */
static const char *shell_word(const char *text, char *out, size_t size) {
	return mb_shell_quote(text, out, size) != NULL ? out : text;
}

/* mode defines */
typedef enum {
	MBBACKANGLE_AMP = 1,
	MBBACKANGLE_SS  = 2,
} backangle_kind_t;
static const double MBBACKANGLE_INNERSWATHLIMIT = 15.0;
typedef enum {
	MBBACKANGLE_BEAMPATTERN_EMPIRICAL = 0,
	MBBACKANGLE_BEAMPATTERN_SIDESCAN  = 1,
} beampattern_t;

/* define grid structure */
struct mbba_grid_struct {
	mb_path file;
	mb_path projectionname;
	int projection_mode;
	mb_path projection_id;
	float nodatavalue;
	int nxy;
	int n_columns;
	int n_rows;
	double min;
	double max;
	double xmin;
	double xmax;
	double ymin;
	double ymax;
	double dx;
	double dy;
	float *data;
};

static const char program_name[] = "mbbackangle";
static const char help_message[] =
    "MBbackangle reads a swath sonar data file and generates a set\n"
    "  of tables containing the average amplitude an/or sidescan values\n"
    "  as a function of the angle of interaction (grazing angle)\n"
    "  with the seafloor. Each table represents the symmetrical\n"
    "  average function for a user defined number of pings. The tables\n"
    "  are output to a \".aga\" and \".sga\" files that can be applied\n"
    "  by MBprocess.";
static const char usage_message[] =
    "mbbackangle -Ifile "
    "[-Akind -Bmode[/beamwidth/depression] -Fformat -Ggridmode/angle/min/max/n_columns/n_rows "
    "-Emin/max -L -Mdb|linear -Nnangles/angle_max -Oresponsefile -Ppings -Q -Rrefangle -S -Ttopogridfile -U -Zaltitude -V -H]\n"
    "\t--average=db|linear {-M}\n"
    "\t--reference-interval=min/max {-Emin/max}\n"
    "\t--remove-lambert {-L}\n"
    "\t--response=file {-Ofile}\n"
    "\t--response-only {-U}\n";

EXTERN_MSC int GMT_mbbackangle(void *API, int mode, void *args);

#define MB_MAX2(a,b) ((a) > (b) ? (a) : (b))
#define MB_MIN2(a,b) ((a) < (b) ? (a) : (b))

/*--------------------------------------------------------------------*/
static int output_table(int verbose, void *V_API, struct MB_GMT_TEXT *tfp, int ntable, int nping, double time_d, int nangles, double angle_max,
                        double dangle, bool symmetry, int *nmean, double *mean, double *sigma, const double *lin, int *error) {
	struct GMTAPI_CTRL *API = (struct GMTAPI_CTRL *)V_API;
	if (verbose >= 2) {
		GMT_Report(API, GMT_MSG_NORMAL, "\ndbg2  MBBACKANGLE function <%s> called\n", __func__);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Input arguments:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       verbose:         %d\n", verbose);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       tfp:             %p\n", (void *)tfp);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       ntable:          %d\n", ntable);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       nping:           %d\n", nping);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       time_d:          %f\n", time_d);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       nangles:         %d\n", nangles);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       angle_max:       %f\n", angle_max);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       dangle:          %f\n", dangle);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       symmetry:        %d\n", symmetry);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       mean and sigma:\n");
		for (int i = 0; i < nangles; i++)
			GMT_Report(API, GMT_MSG_NORMAL, "dbg2         %d %f %d %f %f\n", i, (i * dangle), nmean[i], mean[i], sigma[i]);
	}

	/* process sums and print out results */
	int time_i[7];
	mb_get_date(verbose, time_d, time_i);
	mb_gmt_text_put(tfp, "# table: %d\n", ntable);
	mb_gmt_text_put(tfp, "# nping: %d\n", nping);
	mb_gmt_text_put(tfp, "# time:  %4d/%2.2d/%2.2d %2.2d:%2.2d:%2.2d.%6.6d    %16.6f\n", time_i[0], time_i[1], time_i[2], time_i[3],
	        time_i[4], time_i[5], time_i[6], time_d);
	mb_gmt_text_put(tfp, "# nangles: %d\n", nangles);

	for (int i = 0; i < nangles; i++) {
		const double angle = -angle_max + i * dangle;
		int i0;
		int i1;
		if (fabs(angle) > MBBACKANGLE_INNERSWATHLIMIT) {
			i0 = MB_MAX2(i - 1, 0);
			i1 = MB_MIN2(i + 1, nangles - 1);
		}
		else {
			i0 = i;
			i1 = i;
		}
		double amean = 0.0;
		double sum = 0.0;
		double sumsq = 0.0;
		double sumn = 0.0;
		double sumlin = 0.0;
		for (int ii = i0; ii <= i1; ii++) {
			sum += mean[ii];
			sumsq += sigma[ii];
			sumn += nmean[ii];
			if (lin != NULL)
				sumlin += lin[ii];
			if (symmetry) {
				const int jj = nangles - ii - 1;
				sum += mean[jj];
				sumsq += sigma[jj];
				sumn += nmean[jj];
				if (lin != NULL)
					sumlin += lin[jj];
			}
		}
		double asigma = 0.0;
		if (sumn > 0.0) {
			amean = sum / sumn;
			asigma = sqrt((sumsq / sumn) - amean * amean);
			/* linear averaging: the mean of the intensities, in dB; the standard
			   deviation stays that of the dB values */
			if (lin != NULL && sumlin > 0.0)
				amean = 10.0 * log10(sumlin / sumn);
		}
		mb_gmt_text_put(tfp, "%7.4f %12.4f %12.4f\n", angle, amean, asigma);
	}
	mb_gmt_text_put(tfp, "#\n");
	mb_gmt_text_put(tfp, "#\n");

	const int status = MB_SUCCESS;

	if (verbose >= 2) {
		GMT_Report(API, GMT_MSG_NORMAL, "\ndbg2  MBBACKANGLE function <%s> completed\n", __func__);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Return values:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       error:           %d\n", *error);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Return status:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       status:          %d\n", status);
	}

	return (status);
}
/*--------------------------------------------------------------------*/
static int output_model(int verbose, void *V_API, struct MB_GMT_TEXT *tfp, double beamwidth, double depression, double ref_angle, int ntable,
                        int nping, double time_d, double altitude, int nangles, double angle_max, double dangle, bool symmetry,
                        int *nmean, double *mean, double *sigma, const double *lin, int *error) {
	struct GMTAPI_CTRL *API = (struct GMTAPI_CTRL *)V_API;
	(void)symmetry;
	if (verbose >= 2) {
		GMT_Report(API, GMT_MSG_NORMAL, "\ndbg2  MBBACKANGLE function <%s> called\n", __func__);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Input arguments:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       verbose:         %d\n", verbose);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       tfp:             %p\n", (void *)tfp);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       beamwidth:       %f\n", beamwidth);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       depression:      %f\n", depression);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       ref_angle:       %f\n", ref_angle);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       ntable:          %d\n", ntable);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       nping:           %d\n", nping);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       time_d:          %f\n", time_d);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       altitude:        %f\n", altitude);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       nangles:         %d\n", nangles);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       angle_max:       %f\n", angle_max);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       dangle:          %f\n", dangle);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       symmetry:        %d\n", symmetry);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       mean and sigma:\n");
		for (int i = 0; i < nangles; i++)
			GMT_Report(API, GMT_MSG_NORMAL, "dbg2         %d %f %d %f %f\n", i, (i * dangle), nmean[i], mean[i], sigma[i]);
	}

	/* get average amplitude at reference angle */
	const int iref = (angle_max - ref_angle) / dangle;
	const int i0 = MB_MAX2(iref - 1, 0);
	const int i1 = MB_MIN2(iref + 1, nangles - 1);
	double ref_amp = 0.0;
	double sum = 0.0;
	double sumsq = 0.0;
	double sumn = 0.0;
	double sumlin = 0.0;
	for (int ii = i0; ii <= i1; ii++) {
		sum += mean[ii];
		sumsq += sigma[ii];
		sumn += nmean[ii];
		const int jj = nangles - ii - 1;
		sum += mean[jj];
		sumsq += sigma[jj];
		sumn += nmean[jj];
		if (lin != NULL)
			sumlin += lin[ii] + lin[jj];
	}
	double asigma = 0.0;
	if (sumn > 0.0) {
		ref_amp = sum / sumn;
		asigma = sqrt((sumsq / sumn) - ref_amp * ref_amp);
		if (lin != NULL && sumlin > 0.0)
			ref_amp = 10.0 * log10(sumlin / sumn);
	}

	/* get model that combines gaussian with 1/r
	    - gaussian must drop to 0.7 max at 0.5 * beamwidth
	    - model must equal ref_amp at ref_angle */
	double del = (90.0 - depression) - 0.5 * beamwidth;
	const double aa = -log(0.1) / (del * del);
	del = 90.0 - depression - ref_angle;
	double range = altitude / cos(DTR * ref_angle);
	const double factor = ref_amp * range * range / exp(-aa * del * del);

	/* process sums and print out results */
	int time_i[7];
	mb_get_date(verbose, time_d, time_i);
	mb_gmt_text_put(tfp, "# table: %d\n", ntable);
	mb_gmt_text_put(tfp, "# nping: %d\n", nping);
	mb_gmt_text_put(tfp, "# time:  %4d/%2.2d/%2.2d %2.2d:%2.2d:%2.2d.%6.6d    %16.6f\n", time_i[0], time_i[1], time_i[2], time_i[3],
	        time_i[4], time_i[5], time_i[6], time_d);
	mb_gmt_text_put(tfp, "# nangles: %d\n", nangles);
	for (int i = 0; i < nangles; i++) {
		const double angle = -angle_max + i * dangle;
		del = fabs(angle) - (90 - depression);
		range = altitude / cos(DTR * fabs(angle));
		const double amean = factor * exp(-aa * del * del) / (range * range);
		mb_gmt_text_put(tfp, "%7.4f %12.4f %12.4f\n", angle, amean, asigma);
	}
	mb_gmt_text_put(tfp, "#\n");
	mb_gmt_text_put(tfp, "#\n");

	const int status = MB_SUCCESS;

	if (verbose >= 2) {
		GMT_Report(API, GMT_MSG_NORMAL, "\ndbg2  MBBACKANGLE function <%s> completed\n", __func__);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Return values:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       error:           %d\n", *error);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Return status:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       status:          %d\n", status);
	}

	return (status);
}
/*--------------------------------------------------------------------*/

/*--------------------------------------------------------------------*/
/* Read the topography grid used by the backscatter level reduction of a file
   (AMPSSCORRTOPOFILE in its parameter file), with the grid bounds brought to the
   longitude domain in use. */
static int mbbackangle_read_bs_grid(int verbose, const char *file, int lonflip, struct mbba_grid_struct *grid,
                                    int *error) {
	if (grid->data != NULL)
		mb_freed(verbose, __FILE__, __LINE__, (void **)&grid->data, error);
	memset(grid, 0, sizeof(struct mbba_grid_struct));
	snprintf(grid->file, sizeof(grid->file), "%s", file);
	const int status = mb_read_gmt_grd(verbose, grid->file, &grid->projection_mode, grid->projection_id, &grid->nodatavalue,
	                                   &grid->nxy, &grid->n_columns, &grid->n_rows, &grid->min, &grid->max, &grid->xmin,
	                                   &grid->xmax, &grid->ymin, &grid->ymax, &grid->dx, &grid->dy, &grid->data, NULL,
	                                   NULL, error);
	if (status == MB_SUCCESS) {
		if (lonflip == -1 && grid->xmax > 180.0) {
			grid->xmin -= 360.0;
			grid->xmax -= 360.0;
		}
		else if (lonflip == 0 && grid->xmin > 180.0) {
			grid->xmin -= 360.0;
			grid->xmax -= 360.0;
		}
		else if (lonflip == 0 && grid->xmax < -180.0) {
			grid->xmin += 360.0;
			grid->xmax += 360.0;
		}
		else if (lonflip == 1 && grid->xmin < -180.0) {
			grid->xmin += 360.0;
			grid->xmax += 360.0;
		}
	}
	return (status);
}

/*--------------------------------------------------------------------*/
/* Angular response product (--response): per table window and for the whole run,
   the beam count, the mean of the linear intensities, the mean and the standard
   deviation in dB of the values per angle bin, with the window's time, position,
   heading, depth, across-track slope and backscatter level state. */
struct mbba_response_sums {
	int nangles;
	int *count;
	double *sum_db;  /* sum of the values (dB) */
	double *sum_db2; /* sum of their squares */
	double *sum_lin; /* sum of the linear intensities 10^(value / 10) */
	int side_count[2];     /* values on the port [0] and starboard [1] side */
	double side_lon[2];    /* sums of their longitudes, */
	double side_lat[2];    /* latitudes, */
	double side_depth[2];  /* depths (m) */
	double side_xtrack[2]; /* and across-track distances (m) */
};
struct mbba_response_window {
	int npings;
	double time_d;
	double lon;
	double lat;
	double heading_x;
	double heading_y;
	int ndepth;
	double depth;
	int nslope;
	double slope;
	double slope2;
	int state[2];        /* level state of amplitude [0] and sidescan [1] of the first ping with a known
	                        state (-1: none known) */
	bool state_mixed[2]; /* pings with another known state in the window */
};

static int mbba_response_alloc(int verbose, struct mbba_response_sums *sums, int nangles, int *error) {
	memset(sums, 0, sizeof(struct mbba_response_sums));
	sums->nangles = nangles;
	int status = mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(int), (void **)&sums->count, error);
	if (status == MB_SUCCESS)
		status = mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sums->sum_db, error);
	if (status == MB_SUCCESS)
		status = mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sums->sum_db2, error);
	if (status == MB_SUCCESS)
		status = mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sums->sum_lin, error);
	if (status == MB_SUCCESS)
		for (int i = 0; i < nangles; i++) {
			sums->count[i] = 0;
			sums->sum_db[i] = 0.0;
			sums->sum_db2[i] = 0.0;
			sums->sum_lin[i] = 0.0;
		}
	return (status);
}

static void mbba_response_free(int verbose, struct mbba_response_sums *sums, int *error) {
	mb_freed(verbose, __FILE__, __LINE__, (void **)&sums->count, error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&sums->sum_db, error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&sums->sum_db2, error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&sums->sum_lin, error);
}

static void mbba_response_add(struct mbba_response_sums *sums, int j, double value) {
	if (j < 0 || j >= sums->nangles || !isfinite(value))
		return;
	sums->count[j]++;
	sums->sum_db[j] += value;
	sums->sum_db2[j] += value * value;
	sums->sum_lin[j] += pow(10.0, 0.1 * value);
}

/* position of a value on its side of the swath (negative angles to port) */
static void mbba_response_side(struct mbba_response_sums *sums, double angle, double lon, double lat, double depth,
                               double xtrack) {
	const int k = angle < 0.0 ? 0 : 1;
	sums->side_count[k]++;
	sums->side_lon[k] += lon;
	sums->side_lat[k] += lat;
	sums->side_depth[k] += depth;
	sums->side_xtrack[k] += xtrack;
}

static void mbba_response_ping(struct mbba_response_window *window, double time_d, double navlon, double navlat,
                               double heading, double depth, bool slope_ok, double slope, int amp_state, int ss_state) {
	window->npings++;
	window->time_d += time_d;
	window->lon += navlon;
	window->lat += navlat;
	window->heading_x += sin(DTR * heading);
	window->heading_y += cos(DTR * heading);
	if (depth > 0.0) {
		window->ndepth++;
		window->depth += depth;
	}
	if (slope_ok) {
		window->nslope++;
		window->slope += slope;
		window->slope2 += slope * slope;
	}
	const int states[2] = {amp_state, ss_state};
	for (int k = 0; k < 2; k++)
		if (states[k] >= 0) {
			if (window->state[k] < 0)
				window->state[k] = states[k];
			else if (states[k] != window->state[k])
				window->state_mixed[k] = true;
		}
}

/* across-track seafloor slope of a ping (degrees, positive when the seafloor is
   deeper to starboard) from a straight-line fit of the usable depths */
static bool mbba_ping_slope(int nbeams, const char *beamflag, const double *bath, const double *bathacrosstrack,
                            double *slope) {
	double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
	int n = 0;
	for (int i = 0; i < nbeams; i++)
		if (mb_beam_ok(beamflag[i])) {
			sx += bathacrosstrack[i];
			sy += bath[i];
			sxx += bathacrosstrack[i] * bathacrosstrack[i];
			sxy += bathacrosstrack[i] * bath[i];
			n++;
		}
	const double d = n * sxx - sx * sx;
	if (n < 10 || d <= 0.0)
		return (false);
	*slope = RTD * atan((n * sxy - sx * sy) / d);
	return (true);
}

static void mbba_response_write(FILE *fp, int data_index, const char *label, const char *swathfile,
                                const struct mb_process_struct *process, double angle_max, double dangle,
                                struct mbba_response_sums *sums, struct mbba_response_window *window) {
	if (window->npings > 0) {
		const double time_d = window->time_d / window->npings;
		int time_i[7];
		mb_get_date(0, time_d, time_i);
		double heading = RTD * atan2(window->heading_x, window->heading_y);
		if (heading < 0.0)
			heading += 360.0;
		fprintf(fp, "# window: %s\n", label);
		fprintf(fp, "# data: %s\n", data_index == 0 ? "beam amplitude" : "sidescan");
		fprintf(fp, "# file: %s\n", swathfile);
		fprintf(fp, "# pings: %d\n", window->npings);
		fprintf(fp, "# time: %4d/%2.2d/%2.2d %2.2d:%2.2d:%2.2d.%6.6d %16.6f\n", time_i[0], time_i[1], time_i[2], time_i[3],
		        time_i[4], time_i[5], time_i[6], time_d);
		fprintf(fp, "# position: %.8f %.8f\n", window->lon / window->npings, window->lat / window->npings);
		fprintf(fp, "# heading: %.2f\n", heading);
		if (window->ndepth > 0)
			fprintf(fp, "# depth: %.2f\n", window->depth / window->ndepth);
		else
			fprintf(fp, "# depth: nan\n");
		if (window->nslope > 0) {
			const double mean = window->slope / window->nslope;
			fprintf(fp, "# slope: %.3f %.3f\n", mean, sqrt(MAX(window->slope2 / window->nslope - mean * mean, 0.0)));
		}
		else
			fprintf(fp, "# slope: nan nan\n");
		if (window->state[data_index] >= 0)
			fprintf(fp, "# level_state: 0x%x%s\n", window->state[data_index], window->state_mixed[data_index] ? " mixed" : "");
		else
			fprintf(fp, "# level_state: unknown\n");
		if (process != NULL) {
			fprintf(fp, "# bslevel: %d %d %d\n", process->mbp_bslevel_mode, process->mbp_bslevel_slope,
			        process->mbp_bslevel_lambert);
			fprintf(fp, "# bspattern: %d %s\n", process->mbp_bspattern_mode,
			        process->mbp_bspattern_file[0] != '\0' ? process->mbp_bspattern_file : "none");
		}
		for (int k = 0; k < 2; k++)
			if (sums->side_count[k] > 0) {
				const double n = sums->side_count[k];
				fprintf(fp, "# side: %s %.8f %.8f %.2f %.2f %d\n", k == 0 ? "port" : "starboard", sums->side_lon[k] / n,
				        sums->side_lat[k] / n, sums->side_depth[k] / n, sums->side_xtrack[k] / n, sums->side_count[k]);
			}
		for (int j = 0; j < sums->nangles; j++)
			if (sums->count[j] > 0) {
				const double mean = sums->sum_db[j] / sums->count[j];
				fprintf(fp, "%7.2f %8d %9.3f %9.3f %8.3f\n", -angle_max + j * dangle, sums->count[j],
				        10.0 * log10(sums->sum_lin[j] / sums->count[j]), mean,
				        sqrt(MAX(sums->sum_db2[j] / sums->count[j] - mean * mean, 0.0)));
			}
		fprintf(fp, "#\n");
	}
	for (int j = 0; j < sums->nangles; j++) {
		sums->count[j] = 0;
		sums->sum_db[j] = 0.0;
		sums->sum_db2[j] = 0.0;
		sums->sum_lin[j] = 0.0;
	}
	for (int k = 0; k < 2; k++) {
		sums->side_count[k] = 0;
		sums->side_lon[k] = 0.0;
		sums->side_lat[k] = 0.0;
		sums->side_depth[k] = 0.0;
		sums->side_xtrack[k] = 0.0;
	}
}

static void mbba_response_window_reset(struct mbba_response_window *window) {
	memset(window, 0, sizeof(struct mbba_response_window));
	window->state[0] = -1;
	window->state[1] = -1;
}

/*--------------------------------------------------------------------*/

/* --- Control structure ---------------------------------------------- */

struct MBBACKANGLE_CTRL {
	int verbose;	/* the program's -V/-v count */
	struct mbba_H { bool active; } H;
	struct mba_A { bool active; bool amplitude; bool sidescan; } A;	/* -A1 -A2: both */
	struct mba_B { bool active; beampattern_t beammode; double beamwidth; double depression; } B;
	struct mba_C { bool active; } C;
	struct mba_D { bool active; } D;
	struct mba_E { bool active; double min, max; } E;	/* reference interval for the parameter files */
	struct mba_F { bool active; int format; } F;
	struct mba_G { bool active; int mode; double angle; double ampmin; double ampmax; int n_columns; int n_rows; } G_amp;
	struct mba_Gs { bool active; double angle; double ampmin; double ampmax; int n_columns; int n_rows; } G_ss;
	struct mba_I { bool active; char *inputfile; } I;
	struct mba_L { bool active; } L;	/* remove Lambert's law flattening */
	struct mba_M { bool active; bool linear; } M;	/* averaging */
	struct mba_N { bool active; int nangles; double angle_max; } N;
	struct mba_O { bool active; char file[MB_PATH_MAXLINE]; } O;	/* angular response */
	struct mba_P { bool active; int pings_avg; } P;
	struct mba_Q { bool active; } Q;
	struct mba_R { bool active; double ref_angle; } R;
	struct mba_S { bool active; } S;
	struct mba_T { bool active; char gridfile[MB_PATH_MAXLINE]; } T;
	struct mba_U { bool active; } U;	/* response only */
	struct mba_Z { bool active; double altitude_default; } Z;
};

static void *New_mbbackangle_Ctrl(struct GMT_CTRL *GMT) {
	struct MBBACKANGLE_CTRL *Ctrl = gmt_M_memory(GMT, NULL, 1, struct MBBACKANGLE_CTRL);
	Ctrl->B.beammode = MBBACKANGLE_BEAMPATTERN_EMPIRICAL;
	Ctrl->B.beamwidth = 50.0;
	Ctrl->B.depression = 20.0;
	Ctrl->N.nangles = 81;
	Ctrl->N.angle_max = 80.0;
	Ctrl->P.pings_avg = 50;
	Ctrl->R.ref_angle = 30.0;
	return Ctrl;
}

static void Free_mbbackangle_Ctrl(struct GMT_CTRL *GMT, struct MBBACKANGLE_CTRL *Ctrl) {
	if (!Ctrl) return;
	if (Ctrl->I.inputfile) free(Ctrl->I.inputfile);
	gmt_M_free(GMT, Ctrl);
}

/* Translation table from the program's long options to its short ones (--response-only and
   --remove-lambert are long-only in the program: -U and -L are the letters they get here) */
static struct GMT_KEYWORD_DICTIONARY module_kw[] = {
	/* separator, short_option, long_option, short_directives, long_directives, short_modifiers, long_modifiers, transproc_mask */
	{ 0, 'v', "verbose",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'H', "help",                 "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'Z', "altitude",             "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'N', "angle-bins",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'M', "average",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'B', "beam-pattern-mode",    "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'A', "data-kind",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'D', "dump-output",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'F', "format",               "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'I', "input",                "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'G', "output-grid",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'P', "pings-average",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'R', "reference-angle",      "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'E', "reference-interval",   "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'L', "remove-lambert",       "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'O', "response",             "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'U', "response-only",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'S', "skip-existing",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'Q', "slope-correction",     "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'C', "symmetric-correction", "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'T', "topography-grid",      "", "", "", "", GMT_TP_STANDARD },
	{ 0, '\0', "", "", "", "", "", 0 }  /* End of list marked with empty option and strings */
};

static int usage(struct GMTAPI_CTRL *API, int level) {
	gmt_show_name_and_purpose(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_PURPOSE);
	if (level == GMT_MODULE_PURPOSE) return GMT_NOERROR;
	GMT_Message(API, GMT_TIME_NONE, "usage: %s\n\n", usage_message);
	if (level == GMT_SYNOPSIS) return GMT_MODULE_SYNOPSIS;
	GMT_Message(API, GMT_TIME_NONE, "\n%s\n\n", help_message);
	GMT_Option(API, "V,.");
	return GMT_MODULE_USAGE;
}

static int parse(struct GMT_CTRL *GMT, struct MBBACKANGLE_CTRL *Ctrl, struct GMT_OPTION *options) {
	unsigned int n_errors = 0, n_files = 0;
	struct GMT_OPTION *opt;
	struct GMTAPI_CTRL *API = GMT->parent;

	for (opt = options; opt; opt = opt->next) {
		switch (opt->option) {
		case '<':
			Ctrl->I.active = true;
			if (gmt_check_filearg(GMT, '<', opt->arg, GMT_IN, GMT_IS_DATASET)) {
				Ctrl->I.inputfile = strdup(opt->arg); n_files = 1;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'A':
		case 'a': {
			int tmp;
			if (sscanf(opt->arg, "%d", &tmp) > 0) {
				if (tmp == MBBACKANGLE_SS) Ctrl->A.sidescan = true; if (tmp == MBBACKANGLE_AMP) Ctrl->A.amplitude = true;
				Ctrl->A.active = true;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		}
		case 'B':
		case 'b': {
			double d1, d2;
			int tmp;
			const int n = sscanf(opt->arg, "%d/%lf/%lf", &tmp, &d1, &d2);
			Ctrl->B.beammode = (beampattern_t)tmp;
			if (Ctrl->B.beammode == MBBACKANGLE_BEAMPATTERN_SIDESCAN) {
				if (n >= 2) Ctrl->B.beamwidth = d1;
				if (n >= 3) Ctrl->B.depression = d2;
			}
			Ctrl->B.active = true;
			break;
		}
		case 'C':
		case 'c':
			Ctrl->C.active = true;
			break;
		case 'D':
		case 'd':
			Ctrl->D.active = true;
			break;
		case 'E':
		case 'e':
			if (sscanf(opt->arg, "%lf/%lf", &Ctrl->E.min, &Ctrl->E.max) == 2) Ctrl->E.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'F':
		case 'f':
			if (sscanf(opt->arg, "%d", &Ctrl->F.format) > 0) Ctrl->F.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'G':
		case 'g': {
			int gmode, gi, gj;
			double gangle, gmin, gmax;
			int n = sscanf(opt->arg, "%d/%lf/%lf/%lf/%d/%d", &gmode, &gangle, &gmin, &gmax, &gi, &gj);
			if (n == 5) {
				sscanf(opt->arg, "%d/%lf/%lf/%d/%d", &gmode, &gangle, &gmax, &gi, &gj);
				gmin = 0.0;
				n = 6;
			}
			if (gmode == MBBACKANGLE_AMP && n == 6) {
				Ctrl->G_amp.active = true;
				Ctrl->G_amp.mode = gmode;
				Ctrl->G_amp.angle = gangle;
				Ctrl->G_amp.ampmin = gmin;
				Ctrl->G_amp.ampmax = gmax;
				Ctrl->G_amp.n_columns = gi;
				Ctrl->G_amp.n_rows = gj;
			}
			else if (gmode == MBBACKANGLE_SS && n == 6) {
				Ctrl->G_ss.active = true;
				Ctrl->G_ss.angle = gangle;
				Ctrl->G_ss.ampmin = gmin;
				Ctrl->G_ss.ampmax = gmax;
				Ctrl->G_ss.n_columns = gi;
				Ctrl->G_ss.n_rows = gj;
			}
			break;
		}
		case 'I':
		case 'i':
			if (!gmt_access(GMT, opt->arg, R_OK)) {
				Ctrl->I.inputfile = strdup(opt->arg); Ctrl->I.active = true; n_files = 1;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'L':
		case 'l':
			Ctrl->L.active = true;
			break;
		case 'M':
		case 'm':
			if (strcmp(opt->arg, "linear") == 0 || strcmp(opt->arg, "db") == 0) {
				Ctrl->M.linear = opt->arg[0] == 'l';
				Ctrl->M.active = true;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "The averaging (--average, -M) must be db or linear\n"); n_errors++; }
			break;
		case 'N':
		case 'n':
			if (sscanf(opt->arg, "%d/%lf", &Ctrl->N.nangles, &Ctrl->N.angle_max) >= 1) Ctrl->N.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'O':
		case 'o':
			if (opt->arg[0]) {
				snprintf(Ctrl->O.file, sizeof(Ctrl->O.file), "%s", opt->arg);
				Ctrl->O.active = true;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'P':
		case 'p':
			if (sscanf(opt->arg, "%d", &Ctrl->P.pings_avg) > 0) Ctrl->P.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'Q':
		case 'q':
			Ctrl->Q.active = true;
			break;
		case 'R':
		case 'r':
			if (sscanf(opt->arg, "%lf", &Ctrl->R.ref_angle) > 0) Ctrl->R.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'S':
		case 's':
			Ctrl->S.active = true;
			break;
		case 'T':
		case 't':
			sscanf(opt->arg, "%1023s", Ctrl->T.gridfile);
			Ctrl->T.active = true;
			break;
		case 'U':
		case 'u':
			Ctrl->U.active = true;
			break;
		case 'Z':
		case 'z':
			if (sscanf(opt->arg, "%lf", &Ctrl->Z.altitude_default) > 0) Ctrl->Z.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'V':
		case 'v':
			Ctrl->verbose++;
			break;
		case 'H':
		case 'h':
			Ctrl->H.active = true;
			break;
		default:
			n_errors += gmt_default_option_error(GMT, opt);
			break;
		}
	}

	(void)n_files;
	return n_errors ? GMT_PARSE_ERROR : GMT_NOERROR;
}

#define bailout(code)  { gmt_M_free_options(mode); return code; }
#define Return(code)   { if (T) mb_gmt_text_end(T); if (rfp) fclose(rfp); Free_mbbackangle_Ctrl(GMT, Ctrl); gmt_end_module(GMT, GMT_cpy); bailout(code); }

/*--------------------------------------------------------------------*/
int GMT_mbbackangle(void *V_API, int mode, void *args) {
	FILE *rfp = NULL;	/* the angular response (-O), closed by Return() */
	struct MBBACKANGLE_CTRL *Ctrl = NULL;
	struct MB_GMT_TEXT      *T = NULL;	/* -D: the tables through the GMT API */
	struct GMT_CTRL         *GMT  = NULL, *GMT_cpy = NULL;
	struct GMT_OPTION       *options = NULL;
	struct GMTAPI_CTRL      *API = gmt_get_api_ptr(V_API);
	int gmt_error;

	if (API == NULL) return GMT_NOT_A_SESSION;
	if (mode == GMT_MODULE_PURPOSE) return usage(API, GMT_MODULE_PURPOSE);
	options = GMT_Create_Options(API, mode, args);
	if (API->error) return API->error;
	/* 1: no options is a run of the program (on datalist.mb-1) */
	if ((gmt_error = gmt_report_usage(API, options, 1, usage)) != GMT_NOERROR) bailout(gmt_error);

	if ((GMT = gmt_init_module(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_KEYS, THIS_MODULE_NEEDS, module_kw, &options, &GMT_cpy)) == NULL) bailout(API->error);
	if (GMT_Parse_Common(API, THIS_MODULE_OPTIONS, options)) Return(API->error);

	Ctrl = New_mbbackangle_Ctrl(GMT);
	{ int perr = parse(GMT, Ctrl, options); if (perr) Return(perr); }
	if (Ctrl->H.active) Return(usage(API, GMT_USAGE));

	int verbose = Ctrl->verbose;
	int format, pings, lonflip;
	double bounds[4];
	int btime_i[7], etime_i[7];
	double speedmin, timegap;
	int status = mb_defaults(verbose, &format, &pings, &lonflip, bounds, btime_i, etime_i, &speedmin, &timegap);
	/* reset pings and timegap */
	pings = 1;
	timegap = 10000000.0;

	bool sidescan_on = false;
	bool amplitude_on = false;
	if (Ctrl->A.active) {
		sidescan_on  = Ctrl->A.sidescan;
		amplitude_on = Ctrl->A.amplitude;
	}
	beampattern_t beammode = Ctrl->B.beammode;
	double ssbeamwidth     = Ctrl->B.beamwidth;
	double ssdepression    = Ctrl->B.depression;
	bool   dump            = Ctrl->D.active;
	bool   symmetry        = Ctrl->C.active;
	int    corr_symmetry   = Ctrl->C.active ? MBP_SSCORR_SYMMETRIC : MBP_SSCORR_ASYMMETRIC;

	bool gridamp           = Ctrl->G_amp.active;
	double gridampangle    = gridamp ? Ctrl->G_amp.angle  : 0.0;
	double gridampmin      = gridamp ? Ctrl->G_amp.ampmin : 0.0;
	double gridampmax      = gridamp ? Ctrl->G_amp.ampmax : 0.0;
	int    gridampn_columns = gridamp ? Ctrl->G_amp.n_columns : 0;
	int    gridampn_rows    = gridamp ? Ctrl->G_amp.n_rows    : 0;
	double gridampdx       = gridamp ? 2.0 * gridampangle / (gridampn_columns - 1) : 0.0;
	double gridampdy       = gridamp ? (gridampmax - gridampmin) / (gridampn_rows - 1) : 0.0;

	bool gridss            = Ctrl->G_ss.active;
	double gridssangle     = gridss ? Ctrl->G_ss.angle  : 0.0;
	double gridssmin       = gridss ? Ctrl->G_ss.ampmin : 0.0;
	double gridssmax       = gridss ? Ctrl->G_ss.ampmax : 0.0;
	int    gridssn_columns = gridss ? Ctrl->G_ss.n_columns : 0;
	int    gridssn_rows    = gridss ? Ctrl->G_ss.n_rows    : 0;
	double gridssdx        = gridss ? 2.0 * gridssangle / (gridssn_columns - 1) : 0.0;
	double gridssdy        = gridss ? (gridssmax - gridssmin) / (gridssn_rows - 1) : 0.0;

	char read_file[MB_PATH_MAXLINE];
	strcpy(read_file, Ctrl->I.active ? Ctrl->I.inputfile : "datalist.mb-1");

	if (Ctrl->F.active) format = Ctrl->F.format;

	int    nangles          = Ctrl->N.nangles;
	double angle_max        = Ctrl->N.angle_max;
	int    pings_avg        = Ctrl->P.pings_avg;
	bool   corr_slope       = Ctrl->Q.active;
	double ref_angle        = Ctrl->R.ref_angle;
	bool   skip_existing    = Ctrl->S.active;
	double altitude_default = Ctrl->Z.altitude_default;
	mb_path response_file = "";
	snprintf(response_file, sizeof(response_file), "%s", Ctrl->O.file);
	const bool response_only = Ctrl->U.active;
	const bool remove_lambert = Ctrl->L.active;
	const bool average_linear = Ctrl->M.linear; /* table values from the mean of the linear intensities */
	const bool ref_interval_set = Ctrl->E.active; /* reference interval for the parameter files */
	const double ref_min = Ctrl->E.min;
	const double ref_max = Ctrl->E.max;

	/* topography parameters */
	struct mbba_grid_struct grid;
	memset(&grid, 0, sizeof(struct mbba_grid_struct));
	bool corr_topogrid = Ctrl->T.active;
	if (corr_topogrid)
		strcpy(grid.file, Ctrl->T.gridfile);

	int error = MB_ERROR_NO_ERROR;
	char user[256], host[256], date[32];
	status = mb_user_host_date(verbose, user, host, date, &error);

	if (verbose == 1) {
		fprintf(stderr, "\nProgram %s\n", program_name);
		fprintf(stderr, "MB-system Version %s\n", MB_VERSION);
	}

	double btime_d;
	double etime_d;

	void *datalist;
	double file_weight;
	char swathfile[MB_PATH_MAXLINE];
	char dfile[MB_PATH_MAXLINE];
	char amptablefile[MB_PATH_MAXLINE] = "";	/* empty under -D (was uninitialized: the dump printed stack contents) */
	char sstablefile[MB_PATH_MAXLINE] = "";
	struct MB_GMT_TEXT *atfp = NULL;	/* the tables: the .aga/.sga files, or with -D the GMT API */
	struct MB_GMT_TEXT *stfp = NULL;
	int beams_bath;
	int beams_amp;
	int pixels_ss;

	/* ESF File read */
	struct mb_esf_struct esf;

	/* MBIO read values */
	void *mbio_ptr = NULL;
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
	double *bathacrosstrack = NULL;
	double *bathalongtrack = NULL;
	double *amp = NULL;
	double *ss = NULL;
	double *ssacrosstrack = NULL;
	double *ssalongtrack = NULL;
	char comment[MB_COMMENT_MAXLINE];

	/* backscatter level reduction (BSLEVELMODE in a file's parameter file) */
	struct mb_process_struct bs_process;
	struct mbba_grid_struct bs_grid;
	memset(&bs_grid, 0, sizeof(struct mbba_grid_struct));
	bool bs_level_on = false;
	bool bs_pattern_on = false;
	struct mb_pr_bspattern_struct *bs_pattern = NULL;
	mb_path bs_pattern_file = "";
	int *rad_sector = NULL;
	double *rad_frequency = NULL;
	double *rad_pulse_length = NULL;
	double *rad_absorption = NULL;
	double *rad_source_level = NULL;
	double *rad_receive_sensitivity = NULL;
	double *rad_tvg = NULL;
	double *rad_ss_mean = NULL;
	double *rad_rx_angle = NULL;
	double *rad_absorption_use = NULL;
	/* CTD cast for the absorption of the level reduction (BSLEVELABSORPTION), kept while
	   the files name the same cast */
	struct mb_pr_ctd_struct bs_ctd;
	memset(&bs_ctd, 0, sizeof(struct mb_pr_ctd_struct));
	mb_path bs_ctd_file = "";
	bool bs_ctd_on = false;

	/* slope calculation variables */
	int nsmooth = 5;
	int ndepths;
	double *depths = NULL;
	double *depthsmooth = NULL;
	double *depthacrosstrack = NULL;
	int nslopes;
	double *slopes = NULL;
	double *slopeacrosstrack = NULL;

	/* angle function variables */
	double dangle;
	double angle_start;
	int ntotavg = 0;
	int *nmeanamp = NULL;
	double *meanamp = NULL;
	double *sigmaamp = NULL;
	int *nmeanss = NULL;
	double *meanss = NULL;
	double *sigmass = NULL;
	int *nmeantotamp = NULL;
	double *meantotamp = NULL;
	double *sigmatotamp = NULL;
	int *nmeantotss = NULL;
	double *meantotss = NULL;
	double *sigmatotss = NULL;
	double *linamp = NULL;    /* sums of the linear intensities 10^(value/10) */
	double *lintotamp = NULL;
	double *linss = NULL;
	double *lintotss = NULL;
	bool linear_amp = false;     /* linear averaging of the current file's tables */
	bool linear_ss = false;
	bool linear_amp_tot = average_linear; /* linear averaging of the total tables (all files) */
	bool linear_ss_tot = average_linear;
	double time_d_totavg;
	double altitude_totavg;
	int amp_corr_type;
	int amp_corr_slope = MBP_AMPCORR_IGNORESLOPE;
	int ss_corr_slope = MBP_SSCORR_IGNORESLOPE;
	int ss_type;
	int ss_corr_type;

	/* amp vs angle grid variables */
	float *gridamphist = NULL;
	float *gridsshist = NULL;
	mb_path gridfile;
	const char *xlabel = "Grazing Angle (degrees)";
	const char *ylabel = "Amplitude";
	mb_path zlabel;
	mb_path title;
	mb_command plot_cmd;
	char qpath[2 * MB_PATH_MAXLINE + 2];
	char qpath2[2 * MB_PATH_MAXLINE + 2];
	const char *projection = "GenericLinear";

	double mtodeglon, mtodeglat;
	double headingx, headingy;
	double slope;
	double bathy;
	double norm;
	int nrectot = 0;
	int namptot = 0;
	int nsstot = 0;
	int ntabletot = 0;
	int plot_status;

	int ix, jy;

	/* set mode if necessary */
	if (!amplitude_on && !sidescan_on) {
		amplitude_on = true;
		sidescan_on = true;
	}
	if (!corr_slope && !corr_topogrid) {
		amp_corr_slope = MBP_AMPCORR_IGNORESLOPE;
		ss_corr_slope = MBP_SSCORR_IGNORESLOPE;
	}
	else if (corr_slope && !corr_topogrid) {
		amp_corr_slope = MBP_AMPCORR_USESLOPE;
		ss_corr_slope = MBP_SSCORR_USESLOPE;
	}
	else if (!corr_slope && corr_topogrid) {
		amp_corr_slope = MBP_AMPCORR_USETOPO;
		ss_corr_slope = MBP_SSCORR_USETOPO;
	}
	else if (corr_slope && corr_topogrid) {
		amp_corr_slope = MBP_AMPCORR_USETOPOSLOPE;
		ss_corr_slope = MBP_SSCORR_USETOPOSLOPE;
	}

	if (verbose >= 2) {
		GMT_Report(API, GMT_MSG_NORMAL, "\ndbg2  Program <%s>\n", program_name);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  MB-system Version %s\n", MB_VERSION);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Control Parameters:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       verbose:          %d\n", verbose);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       format:           %d\n", format);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       pings:            %d\n", pings);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       lonflip:          %d\n", lonflip);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       bounds[0]:        %f\n", bounds[0]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       bounds[1]:        %f\n", bounds[1]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       bounds[2]:        %f\n", bounds[2]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       bounds[3]:        %f\n", bounds[3]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[0]:       %d\n", btime_i[0]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[1]:       %d\n", btime_i[1]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[2]:       %d\n", btime_i[2]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[3]:       %d\n", btime_i[3]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[4]:       %d\n", btime_i[4]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[5]:       %d\n", btime_i[5]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       btime_i[6]:       %d\n", btime_i[6]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[0]:       %d\n", etime_i[0]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[1]:       %d\n", etime_i[1]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[2]:       %d\n", etime_i[2]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[3]:       %d\n", etime_i[3]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[4]:       %d\n", etime_i[4]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[5]:       %d\n", etime_i[5]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       etime_i[6]:       %d\n", etime_i[6]);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       speedmin:         %f\n", speedmin);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       timegap:          %f\n", timegap);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       read_file:        %s\n", read_file);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       dump:             %d\n", dump);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       symmetry:         %d\n", symmetry);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       amplitude_on:     %d\n", amplitude_on);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       sidescan_on:      %d\n", sidescan_on);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       corr_slope:       %d\n", corr_slope);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       corr_topogrid:    %d\n", corr_topogrid);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       grid.file:        %s\n", grid.file);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       nangles:          %d\n", nangles);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       angle_max:        %f\n", angle_max);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       ref_angle:        %f\n", ref_angle);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       beammode:         %d\n", beammode);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       ssbeamwidth:      %f\n", ssbeamwidth);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       ssdepression:     %f\n", ssdepression);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       pings_avg:        %d\n", pings_avg);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       angle_max:        %f\n", angle_max);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       altitude:         %f\n", altitude_default);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridamp:          %d\n", gridamp);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampangle:     %f\n", gridampangle);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampmin:       %f\n", gridampmin);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampmax:       %f\n", gridampmax);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampn_columns: %d\n", gridampn_columns);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampn_rows:    %d\n", gridampn_rows);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampdx:        %f\n", gridampdx);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridampdy:        %f\n", gridampdy);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridss:           %d\n", gridss);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssangle:      %f\n", gridssangle);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssmin:        %f\n", gridssmin);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssmax:        %f\n", gridssmax);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssn_columns:  %d\n", gridssn_columns);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssn_rows:     %d\n", gridssn_rows);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssdx:         %f\n", gridssdx);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       gridssdy:         %f\n", gridssdy);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       skip_existing:    %d\n", skip_existing);
	}

	/* allocate memory for angle arrays */
	if (amplitude_on) {
		mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(int), (void **)&nmeanamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&meanamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sigmaamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(int), (void **)&nmeantotamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&meantotamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sigmatotamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&linamp, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&lintotamp, &error);
	}
	if (sidescan_on) {
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(int), (void **)&nmeanss, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&meanss, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sigmass, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(int), (void **)&nmeantotss, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&meantotss, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&sigmatotss, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&linss, &error);
		if (error == MB_ERROR_NO_ERROR)
			mb_mallocd(verbose, __FILE__, __LINE__, nangles * sizeof(double), (void **)&lintotss, &error);
	}

	/* if error initializing memory then quit */
	if (error != MB_ERROR_NO_ERROR) {
		char *message;
		mb_error(verbose, error, &message);
		GMT_Report(API, GMT_MSG_NORMAL, "\nMBIO Error allocating angle arrays:\n%s\n", message);
		GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_MEMORY_ERROR);
	}

	/* response only: no tables, grids or parameter file changes */
	if (response_only && response_file[0] == '\0') {
		fprintf(stderr, "\nOption --response-only needs --response=file\n");
		fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_RUNTIME_ERROR);
	}
	if (remove_lambert && !response_only) {
		fprintf(stderr, "\nOption --remove-lambert is allowed only with --response-only, so that correction\n");
		fprintf(stderr, "tables are never made from values that mbprocess does not produce\n");
		fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_RUNTIME_ERROR);
	}
	if (response_only) {
		gridamp = false;
		gridss = false;
		skip_existing = false;
		dump = false;
	}

	/* check grid modes */
	if (gridamp && !amplitude_on) gridamp = false;
	if (gridss && !sidescan_on)  gridss  = false;

	/* output some information */
	if (verbose > 0) {
		fprintf(stderr, "\nPings to average:    %d\n", pings_avg);
		fprintf(stderr, "Number of angle bins: %d\n", nangles);
		fprintf(stderr, "Maximum angle:         %f\n", angle_max);
		fprintf(stderr, "Default altitude:      %f\n", altitude_default);
		if (amplitude_on)
			fprintf(stderr, "Working on beam amplitude data...\n");
		if (sidescan_on)
			fprintf(stderr, "Working on sidescan data...\n");
		if (beammode == MBBACKANGLE_BEAMPATTERN_EMPIRICAL)
			fprintf(stderr, "Generating empirical correction tables...\n");
		else if (beammode == MBBACKANGLE_BEAMPATTERN_SIDESCAN)
			fprintf(stderr, "Generating sidescan model correction tables...\n");
		if (corr_slope)
			fprintf(stderr, "Using seafloor slope in calculating correction tables...\n");
		else
			fprintf(stderr, "Using flat bottom assumption in calculating correction tables...\n");
		if (gridamp)
			fprintf(stderr, "Outputting gridded histograms of beam amplitude vs grazing angle...\n");
		if (gridss)
			fprintf(stderr, "Outputting gridded histograms of sidescan amplitude vs grazing angle...\n");
	}

	/* get size of bins */
	dangle = 2 * angle_max / (nangles - 1);
	angle_start = -angle_max - 0.5 * dangle;

	/* initialize histogram */
	if (amplitude_on)
		for (int i = 0; i < nangles; i++) {
			nmeanamp[i] = 0;
			meanamp[i] = 0.0;
			sigmaamp[i] = 0.0;
			nmeantotamp[i] = 0;
			meantotamp[i] = 0.0;
			sigmatotamp[i] = 0.0;
			linamp[i] = 0.0;
			lintotamp[i] = 0.0;
		}
	if (sidescan_on)
		for (int i = 0; i < nangles; i++) {
			nmeanss[i] = 0;
			meanss[i] = 0.0;
			sigmass[i] = 0.0;
			nmeantotss[i] = 0;
			meantotss[i] = 0.0;
			sigmatotss[i] = 0.0;
			linss[i] = 0.0;
			lintotss[i] = 0.0;
		}

	/* get topography grid if specified */
	if (corr_topogrid) {
		grid.data = NULL;
		status = mb_read_gmt_grd(verbose, grid.file, &grid.projection_mode, grid.projection_id, &grid.nodatavalue, &grid.nxy,
		                         &grid.n_columns, &grid.n_rows, &grid.min, &grid.max, &grid.xmin, &grid.xmax, &grid.ymin, &grid.ymax,
		                         &grid.dx, &grid.dy, &grid.data, NULL, NULL, &error);
		if (status == MB_FAILURE) {
			GMT_Report(API, GMT_MSG_NORMAL, "\nUnable to read grd file: %s\n", grid.file);
			GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}

		/* rationalize grid bounds and lonflip */
		if (lonflip == -1) {
			if (grid.xmax > 180.0) {
				grid.xmin -= 360.0;
				grid.xmax -= 360.0;
			}
		}
		else if (lonflip == 0) {
			if (grid.xmin > 180.0) {
				grid.xmin -= 360.0;
				grid.xmax -= 360.0;
			}
			else if (grid.xmax < -180.0) {
				grid.xmin += 360.0;
				grid.xmax += 360.0;
			}
		}
		else if (lonflip == 1) {
			if (grid.xmin < -180.0) {
				grid.xmin += 360.0;
				grid.xmax += 360.0;
			}
		}
		if (grid.xmax > 180.0) {
			lonflip = 1;
		}
		else if (grid.xmin < -180.0) {
			lonflip = -1;
		}
		else {
			lonflip = 0;
		}
	}

	/* initialize counting variables */
	ntotavg = 0;
	time_d_totavg = 0.0;
	altitude_totavg = 0.0;

	/* angular response product */
	const bool response_on = response_file[0] != '\0';
	struct mbba_response_sums response_amp, response_ss, response_amp_tot, response_ss_tot;
	struct mbba_response_window response_window, response_window_tot;
	mbba_response_window_reset(&response_window);
	mbba_response_window_reset(&response_window_tot);
	if (response_on) {
		if ((rfp = fopen(response_file, "w")) == NULL) {
			fprintf(stderr, "\nUnable to open angular response file %s\n", response_file);
			fprintf(stderr, "Program %s aborted!\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}
		if (mbba_response_alloc(verbose, &response_amp, nangles, &error) != MB_SUCCESS ||
		    mbba_response_alloc(verbose, &response_ss, nangles, &error) != MB_SUCCESS ||
		    mbba_response_alloc(verbose, &response_amp_tot, nangles, &error) != MB_SUCCESS ||
		    mbba_response_alloc(verbose, &response_ss_tot, nangles, &error) != MB_SUCCESS) {
			fprintf(stderr, "\nUnable to allocate memory for the angular response\n");
			fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_RUNTIME_ERROR);
		}
		char user[256], host[256], date[32];
		mb_user_host_date(verbose, user, host, date, &error);
		fprintf(rfp, "## Backscatter angular response generated by program %s\n", program_name);
		fprintf(rfp, "## MB-system Version %s\n", MB_VERSION);
		fprintf(rfp, "## Angular response file format: 1.1\n");
		fprintf(rfp, "## Run by user <%s> on cpu <%s> at <%s>\n", user, host, date);
		fprintf(rfp, "## Input:                  %s\n", read_file);
		fprintf(rfp, "## Pings per window:       %d\n", pings_avg);
		fprintf(rfp, "## Number of angle bins:   %d\n", nangles);
		fprintf(rfp, "## Maximum angle:          %f\n", angle_max);
		fprintf(rfp, "## Slope correction:       %d\n", amp_corr_slope);
		fprintf(rfp, "## Windows follow the correction tables (-P). Each window gives its swath file, the\n");
		fprintf(rfp, "## mean time, position (lon lat), heading, depth (m), across-track seafloor slope\n");
		fprintf(rfp, "## (mean and sd, degrees, positive deeper to starboard), the level state of the values\n");
		fprintf(rfp, "## (MB_RADIO_* bits) and, from the parameter file, BSLEVELMODE BSLEVELSLOPE\n");
		fprintf(rfp, "## BSLEVELLAMBERT and BSPATTERNMODE BSPATTERNFILE, and for each side of the swath\n");
		fprintf(rfp, "## (\"# side:\", port or starboard) the mean longitude, latitude, depth (m) and\n");
		fprintf(rfp, "## across-track distance (m) of its values and their number. Then one line per angle bin:\n");
		fprintf(rfp, "##   angle (deg, negative to port)  count  mean of the linear intensities (dB)\n");
		fprintf(rfp, "##   mean (dB)  standard deviation (dB)\n");
		fprintf(rfp, "## The last window, \"total\", holds all data.\n");
		if (response_only)
			fprintf(rfp, "## Response only: no correction tables made, parameter files unchanged\n");
		if (remove_lambert)
			fprintf(rfp, "## Lambert's law flattening removed for this run (--remove-lambert)\n");
	}

	/* initialize grids */
	if (gridamp) {
		/* allocate memory for output grids */
		status = mb_mallocd(verbose, __FILE__, __LINE__, gridampn_columns * gridampn_rows * sizeof(float), (void **)&gridamphist, &error);

		/* if error initializing memory then quit */
		if (error != MB_ERROR_NO_ERROR) {
			char *message;
			mb_error(verbose, error, &message);
			GMT_Report(API, GMT_MSG_NORMAL, "\nMBIO Error allocating data arrays:\n%s\n", message);
			GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
			mb_memory_clear(verbose, &error);
			Return(GMT_MEMORY_ERROR);
		}
	}
	if (gridss) {
		/* allocate memory for output grids */
		status = mb_mallocd(verbose, __FILE__, __LINE__, gridssn_columns * gridssn_rows * sizeof(float), (void **)&gridsshist, &error);

		/* if error initializing memory then quit */
		if (error != MB_ERROR_NO_ERROR) {
			char *message;
			mb_error(verbose, error, &message);
			GMT_Report(API, GMT_MSG_NORMAL, "\nMBIO Error allocating data arrays:\n%s\n", message);
			GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
			mb_memory_clear(verbose, &error);
			Return(GMT_MEMORY_ERROR);
		}
	}

	/* get format if required */
	if (format == 0)
		mb_get_format(verbose, read_file, NULL, &format, &error);

	/* determine whether to read one file or a list of files */
	const bool read_datalist = format < 0;
	bool read_data;

	/* open file list */
	if (read_datalist) {
		const int look_processed = MB_DATALIST_LOOK_UNSET;
		if (mb_datalist_open(verbose, &datalist, read_file, look_processed, &error) != MB_SUCCESS) {
			GMT_Report(API, GMT_MSG_NORMAL, "\nUnable to open data list file: %s\n", read_file);
			GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}
		read_data = mb_datalist_read(verbose, datalist, swathfile, dfile, &format, &file_weight, &error) == MB_SUCCESS;
	} else {
		/* else copy single filename to be read */
		strcpy(swathfile, read_file);
		read_data = true;
	}

	/* loop over all files to be read */
	while (read_data) {

		bool ok_to_process = true;

		/* obtain format array location - format id will
		    be aliased to current id if old format id given */
		mb_format(verbose, &format, &error);

		/* check that the format supports amplitude or sidescan data */
		{
			int cformat = format;
			int csystem = 0;
			int cbeams_bath_max = 0;
			int cbeams_amp_max = 0;
			int cpixels_ss_max = 0;
			mb_path cformat_name;
			mb_path csystem_name;
			char cformat_description[MB_DESCRIPTION_LENGTH]; /* mb_format_info() fills MB_DESCRIPTION_LENGTH bytes */
			int cnumfile = 0;
			int cfiletype = 0;
			bool cvariable_beams = 0;
			bool ctraveltime = 0;
			bool cbeam_flagging = 0;
			int cplatform_source = 0;
			int cnav_source = 0;
			int csensordepth_source = 0;
			int cheading_source = 0;
			int cattitude_source = 0;
			int csvp_source = 0;
			double cbeamwidth_xtrack = 0.0;
			double cbeamwidth_ltrack = 0.0;
			status = mb_format_info(verbose, &cformat, &csystem, &cbeams_bath_max, &cbeams_amp_max, &cpixels_ss_max,
		                   cformat_name, csystem_name, cformat_description, &cnumfile, &cfiletype,
		                   &cvariable_beams, &ctraveltime, &cbeam_flagging, &cplatform_source, &cnav_source,
		                   &csensordepth_source, &cheading_source, &cattitude_source, &csvp_source, &cbeamwidth_xtrack,
		                   &cbeamwidth_ltrack, &error);
			if (amplitude_on && cbeams_amp_max <= 0 && !cvariable_beams) {
				ok_to_process = false;
				fprintf(stderr, "Skipping swath file: %s because format %d does not include amplitude data\n", swathfile, format);
			}
			if (sidescan_on && cpixels_ss_max <= 0 && !cvariable_beams) {
				ok_to_process = false;
				fprintf(stderr, "Skipping swath file: %s because format %d does not include sidescan data\n", swathfile, format);
			}
		}

		if (ok_to_process && skip_existing) {
			struct stat file_status;
			int input_size, input_modtime, output_size, output_modtime;
			if (stat(swathfile, &file_status) == 0 && (file_status.st_mode & S_IFMT) != S_IFDIR) {
				input_modtime = file_status.st_mtime;
				input_size = file_status.st_size;
			}
			else {
				input_modtime = 0;
				input_size = 0;
			}
			bool output_uptodate = true;
			if (amplitude_on) {
				snprintf(amptablefile, sizeof(amptablefile), "%s.aga", swathfile);
				if (stat(amptablefile, &file_status) == 0 && (file_status.st_mode & S_IFMT) != S_IFDIR) {
					output_modtime = file_status.st_mtime;
					output_size = file_status.st_size;
				}
				else {
					output_modtime = 0;
					output_size = 0;
				}
				if (output_modtime < input_modtime || output_size <= 0) {
					output_uptodate = false;
				}
			}
			if (sidescan_on) {
				snprintf(sstablefile, sizeof(sstablefile), "%s.aga", swathfile);
				if (stat(sstablefile, &file_status) == 0 && (file_status.st_mode & S_IFMT) != S_IFDIR) {
					output_modtime = file_status.st_mtime;
					output_size = file_status.st_size;
				}
				else {
					output_modtime = 0;
					output_size = 0;
				}
				if (output_modtime < input_modtime || output_size <= 0) {
					output_uptodate = false;
				}
			}
			if (output_uptodate)
				ok_to_process = false;
			(void)input_size;
		}

		if (!ok_to_process) {

			/* output information */
			if (verbose > 0) {
				fprintf(stderr, "\nskipping swath file:  %s %d\n", swathfile, format);
			}
		}

		else /* if (ok_to_process) */ {

			/* output information */
			if (verbose > 0) {
				fprintf(stderr, "\nprocessing swath file: %s %d\n", swathfile, format);
			}

			/* initialize reading the swath sonar file */
			if (mb_read_init(verbose, swathfile, format, 1, lonflip, bounds, btime_i, etime_i, speedmin, timegap, &mbio_ptr,
			                           &btime_d, &etime_d, &beams_bath, &beams_amp, &pixels_ss, &error) != MB_SUCCESS) {
				char *message;
				mb_error(verbose, error, &message);
				GMT_Report(API, GMT_MSG_NORMAL, "\nMBIO Error returned from function <mb_read_init>:\n%s\n", message);
				GMT_Report(API, GMT_MSG_NORMAL, "\nMultibeam File <%s> not initialized for reading\n", swathfile);
				GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
				Return(GMT_RUNTIME_ERROR);
			}

			/* set correction modes according to format */
			if (format == MBF_SB2100RW || format == MBF_SB2100B1 || format == MBF_SB2100B2 || format == MBF_EDGJSTAR ||
			    format == MBF_EDGJSTR2 || format == MBF_RESON7KR)
				ss_corr_type = MBP_SSCORR_DIVISION;
			/* format 89 sidescan is linear from snippets and dB from calibrated snippets:
			   ask the format (mb_sidescantype()) */
			else if (format == MBF_MBLDEOIH || format == MBF_RESON7K3)
				ss_corr_type = MBP_SSCORR_UNKNOWN;
			else
				ss_corr_type = MBP_SSCORR_SUBTRACTION;
			if (format == MBF_3DWISSLR || format == MBF_3DWISSLP || format == MBF_RESON7K3)
				amp_corr_type = MBP_AMPCORR_DIVISION;
			else
				amp_corr_type = MBP_AMPCORR_SUBTRACTION;
			if (average_linear && ((amplitude_on && amp_corr_type == MBP_AMPCORR_DIVISION) ||
			                       (sidescan_on && ss_corr_type == MBP_SSCORR_DIVISION)))
				fprintf(stderr, "\nWarning: %s holds linear values; they are averaged as they are, not as intensities\n", swathfile);

			/* allocate memory for data arrays */
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(char), (void **)&beamflag, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(double), (void **)&bath, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_amp * sizeof(double), (void **)&amp, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(double), (void **)&bathacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(double), (void **)&bathalongtrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, pixels_ss * sizeof(double), (void **)&ss, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, pixels_ss * sizeof(double), (void **)&ssacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, pixels_ss * sizeof(double), (void **)&ssalongtrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(double), (void **)&depths, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(double), (void **)&depthsmooth, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, beams_bath * sizeof(double), (void **)&depthacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_mallocd(verbose, __FILE__, __LINE__, (beams_bath + 1) * sizeof(double), (void **)&slopes, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &=
				    mb_mallocd(verbose, __FILE__, __LINE__, (beams_bath + 1) * sizeof(double), (void **)&slopeacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char), (void **)&beamflag, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bath, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double), (void **)&amp, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &=
				    mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &=
				    mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathalongtrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ss, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ssacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double), (void **)&ssalongtrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&depths, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&depthsmooth, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &=
				    mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&depthacrosstrack, &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, 2 * sizeof(double), (void **)&slopes, &error); /* mb_pr_set_bathyslope() writes nbath + 1 slopes */
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, 2 * sizeof(double), (void **)&slopeacrosstrack,
				                           &error);
			if (error == MB_ERROR_NO_ERROR)
				status &= mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, 2 * sizeof(double), (void **)&bathalongtrack,
				                           &error);

			/* if error initializing memory then quit */
			if (error != MB_ERROR_NO_ERROR) {
				char *message;
				mb_error(verbose, error, &message);
				GMT_Report(API, GMT_MSG_NORMAL, "\nMBIO Error allocating data arrays:\n%s\n", message);
				GMT_Report(API, GMT_MSG_NORMAL, "\nProgram <%s> Terminated\n", program_name);
				Return(GMT_MEMORY_ERROR);
			}

			/* backscatter level reduction requested in the file's parameter file: the
			   tables are then made from the reduced values that mbprocess will correct */
			bs_level_on = false;
			bs_pattern_on = false;
			int bs_error = MB_ERROR_NO_ERROR;
			const bool bs_par = mb_pr_readpar(verbose, swathfile, false, &bs_process, &bs_error) == MB_SUCCESS;
			if (remove_lambert && bs_par) {
				if (bs_process.mbp_bslevel_mode != MBP_BSLEVEL_ON)
					fprintf(stderr, "Warning: --remove-lambert has no effect on %s: backscatter level reduction is off\n",
					        swathfile);
				bs_process.mbp_bslevel_lambert = MBP_BSLEVEL_ON;
			}

			/* sidescan recalculation requested in the parameter file: mbprocess corrects
			   the recalculated sidescan, so the table is made from it too */
			const bool ss_recalc = sidescan_on && bs_par && bs_process.mbp_ssrecalc_mode == MBP_SSRECALC_ON;
			const int ss_recalc_pixel_size_set = ss_recalc && bs_process.mbp_ssrecalc_pixelsize != 0.0;
			double ss_recalc_pixel_size = ss_recalc_pixel_size_set ? bs_process.mbp_ssrecalc_pixelsize : 0.0;
			const int ss_recalc_swath_width_set = ss_recalc && bs_process.mbp_ssrecalc_swathwidth != 0.0;
			double ss_recalc_swath_width = ss_recalc_swath_width_set ? bs_process.mbp_ssrecalc_swathwidth : 0.0;
			if (ss_recalc && verbose > 0)
				fprintf(stderr, "  sidescan recalculated as mbprocess will (SSRECALCMODE 1)\n");
			if ((bs_par && (bs_process.mbp_bslevel_mode == MBP_BSLEVEL_ON || bs_process.mbp_bspattern_mode == MBP_BSPATTERN_ON)) ||
			    response_on) {
				bs_level_on = bs_par && bs_process.mbp_bslevel_mode == MBP_BSLEVEL_ON;
				bs_pattern_on = bs_par && bs_process.mbp_bspattern_mode == MBP_BSPATTERN_ON;
				bs_error = MB_ERROR_NO_ERROR;
				mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(int), (void **)&rad_sector, &bs_error);
				double **rad_arrays[] = {&rad_frequency, &rad_pulse_length, &rad_absorption, &rad_source_level,
				                         &rad_receive_sensitivity, &rad_tvg, &rad_ss_mean, &rad_rx_angle, &rad_absorption_use};
				for (size_t k = 0; k < sizeof(rad_arrays) / sizeof(rad_arrays[0]); k++)
					if (bs_error == MB_ERROR_NO_ERROR)
						mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)rad_arrays[k], &bs_error);
				if (bs_error != MB_ERROR_NO_ERROR) {
					fprintf(stderr, "\nUnable to allocate memory for the backscatter level reduction of %s\n", swathfile);
					if (response_on) {
						fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
						Return(GMT_RUNTIME_ERROR);
					}
					bs_level_on = false;
					bs_pattern_on = false;
				}
				if (bs_pattern_on && (bs_pattern_file[0] == '\0' || strcmp(bs_process.mbp_bspattern_file, bs_pattern_file) != 0)) {
					if (bs_pattern == NULL &&
					    mb_mallocd(verbose, __FILE__, __LINE__, sizeof(struct mb_pr_bspattern_struct), (void **)&bs_pattern,
					               &bs_error) != MB_SUCCESS) {
						fprintf(stderr, "\nUnable to allocate memory for the beam pattern table\n");
						fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
						Return(GMT_RUNTIME_ERROR);
					}
					else if (bs_pattern_file[0] != '\0')
						mb_pr_bspattern_free(verbose, bs_pattern, &bs_error);
					bs_pattern_file[0] = '\0';
					if (mb_pr_bspattern_read(verbose, bs_process.mbp_bspattern_file, bs_pattern, &bs_error) != MB_SUCCESS) {
						mb_pr_bspattern_free(verbose, bs_pattern, &bs_error);
						fprintf(stderr, "\nUnable to read the beam pattern table <%s>\n", bs_process.mbp_bspattern_file);
						fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
						Return(GMT_RUNTIME_ERROR);
					}
					snprintf(bs_pattern_file, sizeof(bs_pattern_file), "%s", bs_process.mbp_bspattern_file);
				}
				bs_ctd_on = bs_level_on && bs_process.mbp_bslevel_absorption == MBP_BSLEVEL_ON;
				if (bs_ctd_on && (bs_ctd_file[0] == '\0' || strcmp(bs_process.mbp_bslevel_absorptionfile, bs_ctd_file) != 0)) {
					mb_pr_ctd_free(verbose, &bs_ctd, &bs_error);
					bs_ctd_file[0] = '\0';
					if (mb_pr_ctd_read(verbose, bs_process.mbp_bslevel_absorptionfile, &bs_ctd, &bs_error) != MB_SUCCESS) {
						fprintf(stderr, "\nUnable to read the CTD cast <%s> (BSLEVELABSORPTIONFILE)\n",
						        bs_process.mbp_bslevel_absorptionfile);
						fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
						Return(GMT_RUNTIME_ERROR);
					}
					snprintf(bs_ctd_file, sizeof(bs_ctd_file), "%s", bs_process.mbp_bslevel_absorptionfile);
				}
				if ((bs_process.mbp_bslevel_slope == MBP_AMPCORR_USETOPO || bs_process.mbp_bslevel_slope == MBP_AMPCORR_USETOPOSLOPE) &&
				    strlen(bs_process.mbp_ampsscorr_topofile) > 0 && strcmp(bs_process.mbp_ampsscorr_topofile, bs_grid.file) != 0) {
					if (mbbackangle_read_bs_grid(verbose, bs_process.mbp_ampsscorr_topofile, lonflip, &bs_grid, &bs_error) != MB_SUCCESS) {
						fprintf(stderr, "\nUnable to read grd file: %s\nBackscatter level reduction of %s uses the swath bathymetry.\n",
						        bs_process.mbp_ampsscorr_topofile, swathfile);
						bs_grid.data = NULL;
					}
				}
				if (verbose > 0 && bs_level_on)
					fprintf(stderr, "  backscatter level reduction on (BSLEVELSLOPE %d)\n", bs_process.mbp_bslevel_slope);
				if (verbose > 0 && bs_pattern_on)
					fprintf(stderr, "  beam pattern calibration on (%s)\n", bs_pattern_file);
				if (verbose > 0 && bs_ctd_on)
					fprintf(stderr, "  absorption from the CTD cast %s\n", bs_ctd_file);
			}

			/* the backscatter level reduction computes its angles with BSLEVELSLOPE;
			   warn when the tables are made with another seafloor (-Q, -T) */
			if (bs_level_on && bs_process.mbp_bslevel_slope != amp_corr_slope)
				fprintf(stderr,
				        "\nWarning: the slope correction %d of the command line (-Q, -T) differs from BSLEVELSLOPE %d\n"
				        "in the parameter file of %s: values are reduced and corrected at different grazing angles\n",
				        amp_corr_slope, bs_process.mbp_bslevel_slope, swathfile);

			/* Deal with esf file if avialable */
			if (status == MB_SUCCESS) {
				mb_path esffile;
				mb_esf_load(verbose, program_name, swathfile, true, false, esffile, &esf, &error);
				error = MB_ERROR_NO_ERROR;
			}

			/* initialize grid arrays */
			if (error == MB_ERROR_NO_ERROR) {
				if (gridamp) {
					/* initialize the memory */
					for (int i = 0; i < gridampn_columns * gridampn_rows; i++) {
						gridamphist[i] = 0.0;
					}
				}
				if (gridss) {
					/* initialize the memory */
					for (int i = 0; i < gridssn_columns * gridssn_rows; i++) {
						gridsshist[i] = 0.0;
					}
				}
			}

			/* open output files */
			if (error == MB_ERROR_NO_ERROR && dump) {
				/* the program's stdout: one listing through the GMT API for the whole run */
				if (T == NULL && (T = mb_gmt_text_begin(GMT, options)) == NULL)
					Return(API->error);
				atfp = T;
				stfp = T;
			}
			else if (error == MB_ERROR_NO_ERROR && !response_only) {
				if (amplitude_on) {
					snprintf(amptablefile, sizeof(amptablefile), "%s.aga", swathfile);
					if ((atfp = mb_gmt_text_file(GMT, amptablefile)) == NULL) {
						char *message;
						mb_error(verbose, error, &message);
						GMT_Report(API, GMT_MSG_NORMAL, "\nUnable to open output table file %s\n", amptablefile);
						GMT_Report(API, GMT_MSG_NORMAL, "Program %s aborted!\n", program_name);
						Return(GMT_ERROR_ON_FOPEN);
					}
				}
				if (sidescan_on) {
					snprintf(sstablefile, sizeof(sstablefile), "%s.sga", swathfile);
					if ((stfp = mb_gmt_text_file(GMT, sstablefile)) == NULL) {
						char *message;
						mb_error(verbose, error, &message);
						GMT_Report(API, GMT_MSG_NORMAL, "\nUnable to open output table file %s\n", sstablefile);
						GMT_Report(API, GMT_MSG_NORMAL, "Program %s aborted!\n", program_name);
						Return(GMT_ERROR_ON_FOPEN);
					}
				}
			}

			/* write to output file */
			if (error == MB_ERROR_NO_ERROR) {
				char user2[256], host2[256], date2[32];
				status = mb_user_host_date(verbose, user2, host2, date2, &error);

				/* set comments in table files */
				if (amplitude_on && !response_only) {
					mb_gmt_text_put(atfp, "## Amplitude correction table files generated by program %s\n", program_name);
					mb_gmt_text_put(atfp, "## MB-system Version %s\n", MB_VERSION);
					mb_gmt_text_put(atfp, "## Table file format: 1.0.0\n");
					mb_gmt_text_put(atfp, "## Run by user <%s> on cpu <%s> at <%s>\n", user2, host2, date2);
					mb_gmt_text_put(atfp, "## Input swath file:      %s\n", swathfile);
					mb_gmt_text_put(atfp, "## Input swath format:    %d\n", format);
					mb_gmt_text_put(atfp, "## Output table file:     %s\n", amptablefile);
					mb_gmt_text_put(atfp, "## Pings to average:      %d\n", pings_avg);
					mb_gmt_text_put(atfp, "## Number of angle bins:  %d\n", nangles);
					mb_gmt_text_put(atfp, "## Maximum angle:         %f\n", angle_max);
					mb_gmt_text_put(atfp, "## Default altitude:      %f\n", altitude_default);
					mb_gmt_text_put(atfp, "## Slope correction:      %d\n", amp_corr_slope);
					mb_gmt_text_put(atfp, "## Data type:             beam amplitude\n");
					if (average_linear && amp_corr_type != MBP_AMPCORR_DIVISION)
						mb_gmt_text_put(atfp, "## Averaging:             linear (10 log10 of the mean of 10^(value/10))\n");
				}

				if (sidescan_on && !response_only) {
					mb_gmt_text_put(stfp, "## Sidescan correction table files generated by program %s\n", program_name);
					mb_gmt_text_put(stfp, "## MB-system Version %s\n", MB_VERSION);
					mb_gmt_text_put(stfp, "## Table file format: 1.0.0\n");
					mb_gmt_text_put(stfp, "## Run by user <%s> on cpu <%s> at <%s>\n", user2, host2, date2);
					mb_gmt_text_put(stfp, "## Input swath file:      %s\n", swathfile);
					mb_gmt_text_put(stfp, "## Input swath format:    %d\n", format);
					mb_gmt_text_put(stfp, "## Output table file:     %s\n", sstablefile);
					mb_gmt_text_put(stfp, "## Pings to average:      %d\n", pings_avg);
					mb_gmt_text_put(stfp, "## Number of angle bins:  %d\n", nangles);
					mb_gmt_text_put(stfp, "## Maximum angle:         %f\n", angle_max);
					mb_gmt_text_put(stfp, "## Default altitude:      %f\n", altitude_default);
					mb_gmt_text_put(stfp, "## Slope Correction:      %d\n", ss_corr_slope);
					mb_gmt_text_put(stfp, "## Data type:             sidescan\n");
					if (average_linear && ss_corr_type != MBP_SSCORR_DIVISION)
						mb_gmt_text_put(stfp, "## Averaging:             linear (10 log10 of the mean of 10^(value/10))\n");
				}
			}

			/* initialize counting variables */
			int nrec = 0;
			int namp = 0;
			int nss = 0;
			int navg = 0;
			int ntable = 0;
			double time_d_avg = 0.0;
			double altitude_avg = 0.0;

			/* read and process data */
			while (error <= MB_ERROR_NO_ERROR) {

				/* read a ping of data */
				status = mb_get(verbose, mbio_ptr, &kind, &pings, time_i, &time_d, &navlon, &navlat, &speed, &heading, &distance,
				                &altitude, &sensordepth, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp, bathacrosstrack,
				                bathalongtrack, ss, ssacrosstrack, ssalongtrack, comment, &error);

				/* Apply ESF Edits if available */
				if (esf.nedit > 0 && error == MB_ERROR_NO_ERROR && kind == MB_DATA_DATA) {
					status = mb_esf_apply(verbose, &esf, time_d, 0, beams_bath, beamflag, &error);
				}

				/* recalculate the sidescan as mbprocess will (SSRECALCMODE), so that the
				   table describes the sidescan it is applied to rather than the stored one */
				if (ss_recalc && error == MB_ERROR_NO_ERROR && kind == MB_DATA_DATA) {
					struct mb_io_struct *mb_io_ptr = ((struct mb_io_struct *)mbio_ptr);
					status = mb_insert(verbose, mbio_ptr, mb_io_ptr->store_data, kind, time_i, time_d, navlon, navlat, speed,
					                   heading, beams_bath, beams_amp, pixels_ss, beamflag, bath, amp, bathacrosstrack,
					                   bathalongtrack, ss, ssacrosstrack, ssalongtrack, comment, &error);
					if (status == MB_SUCCESS)
						status = mb_makess(verbose, mbio_ptr, mb_io_ptr->store_data, ss_recalc_pixel_size_set,
						                   &ss_recalc_pixel_size, ss_recalc_swath_width_set, &ss_recalc_swath_width,
						                   bs_process.mbp_ssrecalc_interpolate, &error);
					if (status == MB_SUCCESS)
						status = mb_extract(verbose, mbio_ptr, mb_io_ptr->store_data, &kind, time_i, &time_d, &navlon, &navlat,
						                    &speed, &heading, &beams_bath, &beams_amp, &pixels_ss, beamflag, bath, amp,
						                    bathacrosstrack, bathalongtrack, ss, ssacrosstrack, ssalongtrack, comment, &error);
				}

				/* reduce amplitude and sidescan to backscattering strength as mbprocess will */
				int ping_amp_state = -1;
				int ping_ss_state = -1;
				if ((bs_level_on || bs_pattern_on || response_on) && error == MB_ERROR_NO_ERROR && kind == MB_DATA_DATA) {
					struct mb_io_struct *mb_io_ptr = ((struct mb_io_struct *)mbio_ptr);
					int rad_kind = MB_DATA_NONE;
					int rad_nbeams = 0;
					int amp_state = MB_RADIO_UNKNOWN;
					int ss_state = MB_RADIO_UNKNOWN;
					double bs_normal, bs_oblique, crossover_angle, range_normal, calibration_offset;
					double soundspeed = NAN;
					int rad_error = MB_ERROR_NO_ERROR;
					if (mb_extract_radiometry(verbose, mbio_ptr, mb_io_ptr->store_data, mb_io_ptr->beams_bath_alloc, &rad_kind,
					                          &rad_nbeams, &amp_state, &ss_state, &bs_normal, &bs_oblique, &crossover_angle,
					                          &range_normal, &calibration_offset, &soundspeed, rad_sector, rad_frequency,
					                          rad_pulse_length, rad_absorption, rad_source_level, rad_receive_sensitivity,
					                          rad_tvg, rad_ss_mean, rad_rx_angle, &rad_error) == MB_SUCCESS &&
					    rad_nbeams == beams_bath) {
						ping_amp_state = amp_state;
						ping_ss_state = ss_state;
						int ndepths_bs = 0;
						int nslopes_bs = 0;
						mb_pr_set_bathyslope(verbose, nsmooth, beams_bath, beamflag, bath, bathacrosstrack, &ndepths_bs, depths,
						                     depthacrosstrack, &nslopes_bs, slopes, slopeacrosstrack, depthsmooth, &rad_error);
						struct mb_pr_bs_geometry_struct geometry;
						memset(&geometry, 0, sizeof(geometry));
						geometry.slope_mode = bs_process.mbp_bslevel_slope;
						geometry.sensordepth = sensordepth;
						geometry.altitude = altitude > 0.0 ? altitude : altitude_default;
						geometry.ndepths = ndepths_bs;
						geometry.depths = depths;
						geometry.depthacrosstrack = depthacrosstrack;
						geometry.nslopes = nslopes_bs;
						geometry.slopes = slopes;
						geometry.slopeacrosstrack = slopeacrosstrack;
						geometry.navlon = navlon;
						geometry.navlat = navlat;
						geometry.heading = heading;
						if (bs_grid.data != NULL) {
							geometry.grid_n_columns = bs_grid.n_columns;
							geometry.grid_n_rows = bs_grid.n_rows;
							geometry.grid_xmin = bs_grid.xmin;
							geometry.grid_ymin = bs_grid.ymin;
							geometry.grid_dx = bs_grid.dx;
							geometry.grid_dy = bs_grid.dy;
							geometry.grid_nodatavalue = bs_grid.nodatavalue;
							geometry.grid_data = bs_grid.data;
						}
						int amp_state_new = amp_state;
						int ss_state_new = ss_state;
						if (bs_level_on) {
							double beamwidth_across = bs_process.mbp_bslevel_beamwidth_across;
							double beamwidth_along = bs_process.mbp_bslevel_beamwidth_along;
							if (beamwidth_across <= 0.0 || beamwidth_along <= 0.0) {
								double data_xtrack = 0.0;
								double data_ltrack = 0.0;
								mb_beamwidths(verbose, mbio_ptr, &data_xtrack, &data_ltrack, &rad_error);
								if (beamwidth_across <= 0.0)
									beamwidth_across = data_xtrack;
								if (beamwidth_along <= 0.0)
									beamwidth_along = data_ltrack;
							}
							int namp_reduced, nss_reduced;
							if (bs_ctd_on) {
								int nreplaced = 0;
								mb_pr_ctd_absorption_beams(verbose, &bs_ctd, sensordepth, beams_bath, bath, rad_frequency,
								                           rad_absorption, rad_absorption_use, &nreplaced, &rad_error);
							}
							mb_pr_get_bs_levels(verbose, &geometry, beamwidth_along, beamwidth_across,
							                    soundspeed > 0.0 ? soundspeed : 1500.0,
							                    bs_process.mbp_bslevel_lambert == MBP_BSLEVEL_ON, bs_normal, bs_oblique, crossover_angle,
							                    range_normal, amp_state, ss_state, beams_bath, beamflag,
							                    bathacrosstrack, bathalongtrack, amp, rad_tvg, rad_absorption,
							                    bs_ctd_on ? rad_absorption_use : NULL, rad_pulse_length,
							                    rad_rx_angle, rad_ss_mean, pixels_ss, ss, ssacrosstrack, ssalongtrack,
							                    &amp_state_new, &ss_state_new, &namp_reduced, &nss_reduced, &rad_error);
							ping_amp_state = amp_state_new;
							ping_ss_state = ss_state_new;
						}
						/* as mbprocess: not to amplitudes or sidescan already corrected, or whose manufacturer
						   calibration differs from the table's; the mean samples, not used any more, take the
						   place of amplitudes that are to be kept */
						const int ping_state = amp_state & ~MB_RADIO_BEAM_PATTERN;
						const bool amp_pattern =
						    bs_pattern_on && mb_pr_bspattern_state_ok(bs_pattern, ping_state | (amp_state_new & MB_RADIO_BEAM_PATTERN));
						const bool ss_pattern =
						    bs_pattern_on && mb_pr_bspattern_state_ok(bs_pattern, ping_state | (ss_state_new & MB_RADIO_BEAM_PATTERN));
						if (amp_pattern || ss_pattern) {
							int namp_corrected, nss_corrected, namp_fallback;
							mb_pr_bspattern_apply(verbose, bs_pattern, beams_bath, beamflag, bathacrosstrack,
							                      amp_pattern ? amp : rad_ss_mean, rad_sector,
							                      rad_frequency, rad_pulse_length, rad_rx_angle, ss_pattern ? pixels_ss : 0, ss,
							                      ssacrosstrack, &namp_corrected, &nss_corrected, &namp_fallback, &rad_error);
							if (amp_pattern)
								ping_amp_state |= MB_RADIO_BEAM_PATTERN;
							if (ss_pattern)
								ping_ss_state |= MB_RADIO_BEAM_PATTERN;
						}
					}
				}

				if ((navg > 0 && (error == MB_ERROR_TIME_GAP || error == MB_ERROR_EOF)) || (navg >= pings_avg) ||
				    (navg == 0 && error == MB_ERROR_EOF)) {
					/* write out tables */
					time_d_avg /= navg;
					altitude_avg /= navg;
					/* linear averaging only of values in dB */
					linear_amp = average_linear && amp_corr_type != MBP_AMPCORR_DIVISION;
					linear_ss = average_linear && ss_corr_type != MBP_SSCORR_DIVISION;
					if (response_only) {
						/* no tables */
					}
					else if (beammode == MBBACKANGLE_BEAMPATTERN_EMPIRICAL) {
						if (amplitude_on) {
							output_table(verbose, API, atfp, ntable, navg, time_d_avg, nangles, angle_max, dangle, symmetry, nmeanamp,
							             meanamp, sigmaamp, linear_amp ? linamp : NULL, &error);
						}
						if (sidescan_on) {
							output_table(verbose, API, stfp, ntable, navg, time_d_avg, nangles, angle_max, dangle, symmetry, nmeanss,
							             meanss, sigmass, linear_ss ? linss : NULL, &error);
						}
					}
					else if (beammode == MBBACKANGLE_BEAMPATTERN_SIDESCAN) {
						if (amplitude_on) {
							output_model(verbose, API, atfp, ssbeamwidth, ssdepression, ref_angle, ntable, navg, time_d_avg, altitude_avg,
							             nangles, angle_max, dangle, symmetry, nmeanamp, meanamp, sigmaamp, linear_amp ? linamp : NULL, &error);
						}
						if (sidescan_on) {
							output_model(verbose, API, stfp, ssbeamwidth, ssdepression, ref_angle, ntable, navg, time_d_avg, altitude_avg,
							             nangles, angle_max, dangle, symmetry, nmeanss, meanss, sigmass, linear_ss ? linss : NULL, &error);
						}
					}
					if (response_on) {
						char label[64];
						snprintf(label, sizeof(label), "%d", ntable);
						if (amplitude_on)
							mbba_response_write(rfp, 0, label, swathfile, &bs_process, angle_max, dangle, &response_amp,
							                    &response_window);
						if (sidescan_on)
							mbba_response_write(rfp, 1, label, swathfile, &bs_process, angle_max, dangle, &response_ss,
							                    &response_window);
						mbba_response_window_reset(&response_window);
					}
					ntable++;

					/* reinitialize arrays */
					navg = 0;
					time_d_avg = 0.0;
					altitude_avg = 0.0;
					if (amplitude_on) {
						for (int i = 0; i < nangles; i++) {
							nmeanamp[i] = 0;
							meanamp[i] = 0.0;
							sigmaamp[i] = 0.0;
							linamp[i] = 0.0;
						}
					}
					if (sidescan_on) {
						for (int i = 0; i < nangles; i++) {
							nmeanss[i] = 0;
							meanss[i] = 0.0;
							sigmass[i] = 0.0;
							linss[i] = 0.0;
						}
					}
				}

				/* process the pings */
				if (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP) {
					/* if needed, attempt to get sidescan correction type, from the first
					   survey ping that holds sidescan (format 89 may return a ping without
					   its sidescan record first) */
					bool ping_has_ss = false;
					if (ss_corr_type == MBP_SSCORR_UNKNOWN && kind == MB_DATA_DATA)
						for (int i = 0; i < pixels_ss && !ping_has_ss; i++)
							ping_has_ss = ss[i] > MB_SIDESCAN_NULL;
					if (ss_corr_type == MBP_SSCORR_UNKNOWN && ping_has_ss) {
						status = mb_sidescantype(verbose, mbio_ptr, NULL, &ss_type, &error);
						if (status == MB_SUCCESS) {
							if (ss_type == MB_SIDESCAN_LINEAR) {
								ss_corr_type = MBP_SSCORR_DIVISION;
							}
							else {
								ss_corr_type = MBP_SSCORR_SUBTRACTION;
							}
						}
						else {
							status = MB_SUCCESS;
							error = MB_ERROR_NO_ERROR;
							ss_corr_type = MBP_SSCORR_SUBTRACTION;
						}
					}

					/* increment record counter */
					nrec++;
					navg++;
					ntotavg++;

					/* increment time */
					time_d_avg += time_d;
					altitude_avg += altitude;
					time_d_totavg += time_d;
					altitude_totavg += altitude;
					if (response_on) {
						double ping_slope = 0.0;
						const bool ping_slope_ok = mbba_ping_slope(beams_bath, beamflag, bath, bathacrosstrack, &ping_slope);
						const double ping_depth = altitude > 0.0 ? altitude + sensordepth : 0.0;
						mbba_response_ping(&response_window, time_d, navlon, navlat, heading, ping_depth, ping_slope_ok, ping_slope,
						                   ping_amp_state, ping_ss_state);
						mbba_response_ping(&response_window_tot, time_d, navlon, navlat, heading, ping_depth, ping_slope_ok,
						                   ping_slope, ping_amp_state, ping_ss_state);
					}

					/* get the seafloor slopes */
					if (beams_bath > 0)
						mb_pr_set_bathyslope(verbose, nsmooth, beams_bath, beamflag, bath, bathacrosstrack, &ndepths, depths,
						                     depthacrosstrack, &nslopes, slopes, slopeacrosstrack, depthsmooth, &error);

					/* get distance scaling and heading vector */
					mb_coor_scale(verbose, navlat, &mtodeglon, &mtodeglat);
					headingx = sin(heading * DTR);
					headingy = cos(heading * DTR);

					/* do the amplitude */
					double angle = 0.0;
					double altitude_use = 0.0;
					if (amplitude_on)
						for (int i = 0; i < beams_amp; i++) {
							if (mb_beam_ok(beamflag[i])) {
								namp++;
								if (corr_topogrid) {
									/* incidence angle on the topography grid (mb_pr_get_incidence_grid()),
									   else the flat seafloor angle at the grid depth, else at the beam's own depth
									   (as mbprocess), else at the altitude */
									bool depth_found = false;
									double incidence_across, incidence_along, slope_across, slope_along, range;
									int incidence_error = MB_ERROR_NO_ERROR;
									if (mb_pr_get_incidence_grid(verbose, bathacrosstrack[i], bathalongtrack[i], sensordepth, navlon, navlat, mtodeglon,
									                             mtodeglat, headingx, headingy, grid.n_columns, grid.n_rows, grid.xmin,
									                             grid.ymin, grid.dx, grid.dy, grid.nodatavalue, grid.data, corr_slope, &angle,
									                             &incidence_across, &incidence_along, &bathy, &depth_found, &slope_across,
									                             &slope_along, &range, &incidence_error) != MB_SUCCESS) {
										if (!depth_found && beams_bath == beams_amp && bath[i] > sensordepth) {
											bathy = bath[i];
										}
										else if (!depth_found) {
											if (altitude > 0.0)
												bathy = altitude + sensordepth;
											else
												bathy = altitude_default + sensordepth;
										}
										mb_pr_get_incidence_profile(verbose, bathacrosstrack[i], bathalongtrack[i], bathy - sensordepth, 0.0, false, &angle,
										                            &incidence_along, &slope_across, &range, &incidence_error);
										slope = 0.0;
									}
								}
								else if (beams_bath == beams_amp) {
									status = mb_pr_get_bathyslope(verbose, ndepths, depths, depthacrosstrack, nslopes, slopes,
									                              slopeacrosstrack, bathacrosstrack[i], &bathy, &slope, &error);
									if (status != MB_SUCCESS) {
										if (altitude > 0.0)
											bathy = altitude + sensordepth;
										else
											bathy = altitude_default + sensordepth;
										slope = 0.0;
										status = MB_SUCCESS;
										error = MB_ERROR_NO_ERROR;
									}
									altitude_use = bathy - sensordepth;
									double incidence_along, slope_across, range;
									int incidence_error = MB_ERROR_NO_ERROR;
									mb_pr_get_incidence_profile(verbose, bathacrosstrack[i], bathalongtrack[i], altitude_use, slope, corr_slope, &angle,
									                            &incidence_along, &slope_across, &range, &incidence_error);
								}
								else {
									if (altitude > 0.0)
										bathy = altitude + sensordepth;
									else
										bathy = altitude_default + sensordepth;
									slope = 0.0;
									altitude_use = bathy - sensordepth;
									double incidence_along, slope_across, range;
									int incidence_error = MB_ERROR_NO_ERROR;
									mb_pr_get_incidence_profile(verbose, bathacrosstrack[i], bathalongtrack[i], altitude_use, 0.0, false, &angle,
									                            &incidence_along, &slope_across, &range, &incidence_error);
								}
								if (bathy > 0.0) {
									/* load amplitude into table */
									const int j = (angle - angle_start) / dangle;
									if (j >= 0 && j < nangles) {
										if (response_on) {
											const double value = amp_corr_type == MBP_AMPCORR_DIVISION
											                         ? (amp[i] > 0.0 ? 10.0 * log10(amp[i]) : NAN)
											                         : amp[i];
											mbba_response_add(&response_amp, j, value);
											mbba_response_add(&response_amp_tot, j, value);
											if (isfinite(value))
												mbba_response_side(&response_amp, angle,
												                   navlon + headingy * mtodeglon * bathacrosstrack[i] +
												                       headingx * mtodeglon * bathalongtrack[i],
												                   navlat - headingx * mtodeglat * bathacrosstrack[i] +
												                       headingy * mtodeglat * bathalongtrack[i],
												                   bathy, bathacrosstrack[i]);
										}
										meanamp[j] += amp[i];
										sigmaamp[j] += amp[i] * amp[i];
										nmeanamp[j]++;
										meantotamp[j] += amp[i];
										sigmatotamp[j] += amp[i] * amp[i];
										nmeantotamp[j]++;
										if (average_linear) {
											const double intensity = pow(10.0, 0.1 * amp[i]);
											linamp[j] += intensity;
											lintotamp[j] += intensity;
										}
									}

									/* load amplitude into grid */
									if (gridamp) {
										ix = (angle + gridampangle) / gridampdx;
										jy = (amp[i] - gridampmin) / gridampdy;
										if (ix >= 0 && ix < gridampn_columns && jy >= 0 && jy < gridampn_rows) {
											const int k = ix * gridampn_rows + jy;
											gridamphist[k] += 1.0;
										}
									}
								}

								if (verbose >= 5) {
									GMT_Report(API, GMT_MSG_NORMAL, "dbg5       %d %d: slope:%f altitude:%f xtrack:%f ang:%f\n", nrec, i, slope,
									        altitude_use, bathacrosstrack[i], angle);
								}
							}
						}

					/* do the sidescan */
					if (sidescan_on)
						for (int i = 0; i < pixels_ss; i++) {
							if (ss[i] > MB_SIDESCAN_NULL) {
								nss++;
								if (corr_topogrid) {
									/* incidence angle on the topography grid (mb_pr_get_incidence_grid()),
									   else the flat seafloor angle at the grid depth or the altitude */
									bool depth_found = false;
									double incidence_across, incidence_along, slope_across, slope_along, range;
									int incidence_error = MB_ERROR_NO_ERROR;
									if (mb_pr_get_incidence_grid(verbose, ssacrosstrack[i], ssalongtrack[i], sensordepth, navlon, navlat, mtodeglon,
									                             mtodeglat, headingx, headingy, grid.n_columns, grid.n_rows, grid.xmin,
									                             grid.ymin, grid.dx, grid.dy, grid.nodatavalue, grid.data, corr_slope, &angle,
									                             &incidence_across, &incidence_along, &bathy, &depth_found, &slope_across,
									                             &slope_along, &range, &incidence_error) != MB_SUCCESS) {
										if (!depth_found) {
											if (altitude > 0.0)
												bathy = altitude + sensordepth;
											else
												bathy = altitude_default + sensordepth;
										}
										mb_pr_get_incidence_profile(verbose, ssacrosstrack[i], ssalongtrack[i], bathy - sensordepth, 0.0, false, &angle,
										                            &incidence_along, &slope_across, &range, &incidence_error);
										slope = 0.0;
									}
								}
								else if (beams_bath > 0) {
									status = mb_pr_get_bathyslope(verbose, ndepths, depths, depthacrosstrack, nslopes, slopes,
									                              slopeacrosstrack, ssacrosstrack[i], &bathy, &slope, &error);
									if (status != MB_SUCCESS || bathy <= 0.0) {
										if (altitude > 0.0)
											bathy = altitude + sensordepth;
										else
											bathy = altitude_default + sensordepth;
										slope = 0.0;
										status = MB_SUCCESS;
										error = MB_ERROR_NO_ERROR;
									}
									altitude_use = bathy - sensordepth;
									double incidence_along, slope_across, range;
									int incidence_error = MB_ERROR_NO_ERROR;
									mb_pr_get_incidence_profile(verbose, ssacrosstrack[i], ssalongtrack[i], altitude_use, slope, corr_slope, &angle,
									                            &incidence_along, &slope_across, &range, &incidence_error);
								}
								else {
									if (altitude > 0.0)
										bathy = altitude + sensordepth;
									else
										bathy = altitude_default + sensordepth;
									slope = 0.0;
									altitude_use = bathy - sensordepth;
									double incidence_along, slope_across, range;
									int incidence_error = MB_ERROR_NO_ERROR;
									mb_pr_get_incidence_profile(verbose, ssacrosstrack[i], ssalongtrack[i], altitude_use, 0.0, false, &angle,
									                            &incidence_along, &slope_across, &range, &incidence_error);
								}
								if (bathy > 0.0) {
									/* load amplitude into table */
									const int j = (angle - angle_start) / dangle;
									if (j >= 0 && j < nangles) {
										if (response_on) {
											const double value = ss_corr_type == MBP_SSCORR_DIVISION
											                         ? (ss[i] > 0.0 ? 10.0 * log10(ss[i]) : NAN)
											                         : ss[i];
											mbba_response_add(&response_ss, j, value);
											mbba_response_add(&response_ss_tot, j, value);
											if (isfinite(value))
												mbba_response_side(&response_ss, angle,
												                   navlon + headingy * mtodeglon * ssacrosstrack[i] +
												                       headingx * mtodeglon * ssalongtrack[i],
												                   navlat - headingx * mtodeglat * ssacrosstrack[i] +
												                       headingy * mtodeglat * ssalongtrack[i],
												                   bathy, ssacrosstrack[i]);
										}
										meanss[j] += ss[i];
										sigmass[j] += ss[i] * ss[i];
										nmeanss[j]++;
										meantotss[j] += ss[i];
										sigmatotss[j] += ss[i] * ss[i];
										nmeantotss[j]++;
										if (average_linear) {
											const double intensity = pow(10.0, 0.1 * ss[i]);
											linss[j] += intensity;
											lintotss[j] += intensity;
										}
									}

									/* load amplitude into grid */
									if (gridss) {
										ix = (angle + gridssangle) / gridssdx;
										jy = (ss[i] - gridssmin) / gridssdy;
										if (ix >= 0 && ix < gridssn_columns && jy >= 0 && jy < gridssn_rows) {
											const int k = ix * gridssn_rows + jy;
											gridsshist[k] += 1.0;
										}
									}
								}

								if (verbose >= 5) {
									GMT_Report(API, GMT_MSG_NORMAL, "dbg5kkk       %d %d: slope:%f altitude:%f xtrack:%f ang:%f\n", nrec, i,
									        slope, altitude_use, ssacrosstrack[i], angle);
								}
							}
						}
				}
			}

			/* no ping held sidescan: get the sidescan correction type as before */
			status = MB_SUCCESS;
			error = MB_ERROR_NO_ERROR;
			if (ss_corr_type == MBP_SSCORR_UNKNOWN) {
				if (mb_sidescantype(verbose, mbio_ptr, NULL, &ss_type, &error) == MB_SUCCESS && ss_type == MB_SIDESCAN_LINEAR)
					ss_corr_type = MBP_SSCORR_DIVISION;
				else
					ss_corr_type = MBP_SSCORR_SUBTRACTION;
				error = MB_ERROR_NO_ERROR;
			}

			/* close the swath sonar file */
			status = MB_SUCCESS;
			error = MB_ERROR_NO_ERROR;
			status = mb_close(verbose, &mbio_ptr, &error);

			/* Close ESF file if avialable and open */
			if (esf.edit != NULL || esf.esffp != NULL)
				mb_esf_close(verbose, &esf, &error);

			if (!dump && !response_only && amplitude_on)
				mb_gmt_text_end(atfp);
			if (!dump && !response_only && sidescan_on)
				mb_gmt_text_end(stfp);
			ntabletot += ntable;
			if (amplitude_on && amp_corr_type == MBP_AMPCORR_DIVISION)
				linear_amp_tot = false;
			if (sidescan_on && ss_corr_type == MBP_SSCORR_DIVISION)
				linear_ss_tot = false;
			nrectot += nrec;
			namptot += namp;
			nsstot += nss;

			/* output grids */
			if (gridamp) {
				double ampmax_local = 0.0;
				/* normalize the grid */
				for (ix = 0; ix < gridampn_columns; ix++) {
					norm = 0.0;
					for (jy = 0; jy < gridampn_rows; jy++) {
						const int k = ix * gridampn_rows + jy;
						norm += gridamphist[k];
					}
					if (norm > 0.0) {
						norm *= 0.001;
						for (jy = 0; jy < gridampn_rows; jy++) {
							const int k = ix * gridampn_rows + jy;
							gridamphist[k] /= norm;
							if ((double)gridamphist[k] > ampmax_local) ampmax_local = (double)gridamphist[k];
						}
					}
				}

				/* set the strings */
				snprintf(gridfile, sizeof(gridfile), "%s_aga.grd", swathfile);
				strcpy(zlabel, "Beam Amplitude PDF (X1000)");
				strcpy(title, "Beam Amplitude vs. Grazing Angle PDF");

				/* output the grid */
				mb_write_gmt_grd(verbose, gridfile, gridamphist, MB_DEFAULT_GRID_NODATA, gridampn_columns, gridampn_rows,
				                 (double)(-gridampangle), gridampangle, gridampmin, gridampmax, (double)0.0, ampmax_local, gridampdx,
				                 gridampdy, xlabel, ylabel, zlabel, title, projection, 0, NULL, &error);

				/* run mbm_grdplot */
				memset(plot_cmd, 0, sizeof(plot_cmd));
				snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -JX9/5 -G1 -MGQ100 -MXI%s -L\"File %s - %s:%s\"",
				        shell_word(gridfile, qpath, sizeof(qpath)), shell_word(amptablefile, qpath2, sizeof(qpath2)),
				        gridfile, title, zlabel);
				if (verbose) {
					fprintf(stderr, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
				}
				plot_status = system(plot_cmd);
				if (plot_status == -1) {
					fprintf(stderr, "\nError executing mbm_grdplot on grid file %s\n", gridfile);
				}
			}
			if (gridss) {
				double ampmax_local = 0.0;
				/* normalize the grid */
				for (ix = 0; ix < gridssn_columns; ix++) {
					norm = 0.0;
					for (jy = 0; jy < gridssn_rows; jy++) {
						const int k = ix * gridssn_rows + jy;
						norm += gridsshist[k];
					}
					if (norm > 0.0) {
						norm *= 0.001;
						for (jy = 0; jy < gridssn_rows; jy++) {
							const int k = ix * gridssn_rows + jy;
							gridsshist[k] /= norm;
							if ((double)gridsshist[k] > ampmax_local) ampmax_local = (double)gridsshist[k];
						}
					}
				}

				/* set the strings */
				snprintf(gridfile, sizeof(gridfile), "%s_sga.grd", swathfile);
				strcpy(zlabel, "Sidescan Amplitude PDF (X1000)");
				strcpy(title, "Sidescan Amplitude vs. Grazing Angle PDF");

				/* output the grid */
				mb_write_gmt_grd(verbose, gridfile, gridsshist, MB_DEFAULT_GRID_NODATA, gridssn_columns, gridssn_rows, (double)(-gridssangle),
				                 gridssangle, gridssmin, gridssmax, (double)0.0, ampmax_local, gridssdx, gridssdy, xlabel, ylabel, zlabel,
				                 title, projection, 0, NULL, &error);

				/* run mbm_grdplot */
				memset(plot_cmd, 0, sizeof(plot_cmd));
				snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -JX9/5 -G1 -MGQ100 -MXI%s -L\"File %s - %s:%s\"",
				        shell_word(gridfile, qpath, sizeof(qpath)), shell_word(sstablefile, qpath2, sizeof(qpath2)),
				        gridfile, title, zlabel);
				if (verbose) {
					fprintf(stderr, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
				}
				plot_status = system(plot_cmd);
				if (plot_status == -1) {
					fprintf(stderr, "\nError executing mbm_grdplot on grid file %s\n", gridfile);
				}
			}

			/* set amplitude correction in parameter file */
			if (amplitude_on && !response_only) {
				status &= mb_pr_update_ampcorr(verbose, swathfile, true, amptablefile, amp_corr_type, corr_symmetry, ref_angle,
				                              amp_corr_slope, grid.file, &error);
			}

			/* set the reference interval in parameter file */
			if (ref_interval_set && !response_only && (amplitude_on || sidescan_on))
				status &= mb_pr_update_corrreference(verbose, swathfile, amplitude_on, sidescan_on, ref_min, ref_max, &error);

			/* set sidescan correction in parameter file */
			if (sidescan_on && !response_only) {
				status &= mb_pr_update_sscorr(verbose, swathfile, true, sstablefile, ss_corr_type, corr_symmetry, ref_angle,
				                             ss_corr_slope, grid.file, &error);
			}

			/* output information */
			if (error == MB_ERROR_NO_ERROR && verbose > 0) {
				fprintf(stderr, "%d records processed\n", nrec);
				if (amplitude_on && response_only)
					fprintf(stderr, "%d amplitude data processed\n", namp);
				if (sidescan_on && response_only)
					fprintf(stderr, "%d sidescan data processed\n", nss);
				if (amplitude_on && !response_only) {
					fprintf(stderr, "%d amplitude data processed\n", namp);
					fprintf(stderr, "%d tables written to %s\n", ntable, amptablefile);
				}
				if (sidescan_on && !response_only) {
					fprintf(stderr, "%d sidescan data processed\n", nss);
					fprintf(stderr, "%d tables written to %s\n", ntable, sstablefile);
				}
			}

		}

		/* figure out whether and what to read next */
		if (read_datalist) {
			if ((status = mb_datalist_read(verbose, datalist, swathfile, dfile, &format, &file_weight, &error)) == MB_SUCCESS)
				read_data = true;
			else
				read_data = false;
		}
		else {
			read_data = false;
		}
		status = MB_SUCCESS;
		error = MB_ERROR_NO_ERROR;

		/* end loop over files in list */
	}
	if (read_datalist)
		mb_datalist_close(verbose, &datalist, &error);

	/* write out total tables */
	time_d_totavg /= ntotavg;
	altitude_totavg /= ntotavg;
	if (!dump && !response_only && amplitude_on) {
		snprintf(amptablefile, sizeof(amptablefile), "%s_tot.aga", read_file);
		if ((atfp = mb_gmt_text_file(GMT, amptablefile)) == NULL) {
			error = MB_ERROR_OPEN_FAIL;
			char *message;
			mb_error(verbose, error, &message);
			GMT_Report(API, GMT_MSG_NORMAL, "\nUnable to open output table file %s\n", amptablefile);
			GMT_Report(API, GMT_MSG_NORMAL, "Program %s aborted!\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}
		mb_gmt_text_put(atfp, "## Amplitude correction table files generated by program %s\n", program_name);
		mb_gmt_text_put(atfp, "## MB-system Version %s\n", MB_VERSION);
		mb_gmt_text_put(atfp, "## Table file format: 1.0.0\n");
		mb_gmt_text_put(atfp, "## Run by user <%s> on cpu <%s> at <%s>\n", user, host, date);
		mb_gmt_text_put(atfp, "## Input file:            %s\n", read_file);
		mb_gmt_text_put(atfp, "## Output table file:     %s\n", amptablefile);
		mb_gmt_text_put(atfp, "## Pings to average:      %d\n", pings_avg);
		mb_gmt_text_put(atfp, "## Number of angle bins:  %d\n", nangles);
		mb_gmt_text_put(atfp, "## Maximum angle:         %f\n", angle_max);
		mb_gmt_text_put(atfp, "## Default altitude:      %f\n", altitude_default);
		mb_gmt_text_put(atfp, "## Slope correction:      %d\n", amp_corr_slope);
		mb_gmt_text_put(atfp, "## Data type:             beam amplitude\n");
		if (linear_amp_tot)
			mb_gmt_text_put(atfp, "## Averaging:             linear (10 log10 of the mean of 10^(value/10))\n");
		if (beammode == MBBACKANGLE_BEAMPATTERN_EMPIRICAL) {
			output_table(verbose, API, atfp, 0, ntotavg, time_d_totavg, nangles, angle_max, dangle, symmetry, nmeantotamp, meantotamp,
			             sigmatotamp, linear_amp_tot ? lintotamp : NULL, &error);
		}
		else if (beammode == MBBACKANGLE_BEAMPATTERN_SIDESCAN) {
			output_model(verbose, API, atfp, ssbeamwidth, ssdepression, ref_angle, 0, ntotavg, time_d_totavg, altitude_totavg, nangles,
			             angle_max, dangle, symmetry, nmeantotamp, meantotamp, sigmatotamp, linear_amp_tot ? lintotamp : NULL, &error);
		}
		mb_gmt_text_end(atfp);
	}
	if (!dump && !response_only && sidescan_on) {
		snprintf(sstablefile, sizeof(sstablefile), "%s_tot.sga", read_file);
		if ((stfp = mb_gmt_text_file(GMT, sstablefile)) == NULL) {
			error = MB_ERROR_OPEN_FAIL;
			char *message;
			mb_error(verbose, error, &message);
			GMT_Report(API, GMT_MSG_NORMAL, "\nUnable to open output table file %s\n", sstablefile);
			GMT_Report(API, GMT_MSG_NORMAL, "Program %s aborted!\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}
		mb_gmt_text_put(stfp, "## Sidescan correction table files generated by program %s\n", program_name);
		mb_gmt_text_put(stfp, "## MB-system Version %s\n", MB_VERSION);
		mb_gmt_text_put(stfp, "## Table file format: 1.0.0\n");
		mb_gmt_text_put(stfp, "## Run by user <%s> on cpu <%s> at <%s>\n", user, host, date);
		mb_gmt_text_put(stfp, "## Input file:            %s\n", read_file);
		mb_gmt_text_put(stfp, "## Output table file:     %s\n", sstablefile);
		mb_gmt_text_put(stfp, "## Pings to average:      %d\n", pings_avg);
		mb_gmt_text_put(stfp, "## Number of angle bins:  %d\n", nangles);
		mb_gmt_text_put(stfp, "## Maximum angle:         %f\n", angle_max);
		mb_gmt_text_put(stfp, "## Default altitude:      %f\n", altitude_default);
		mb_gmt_text_put(stfp, "## Slope Correction:      %d\n", ss_corr_slope);
		mb_gmt_text_put(stfp, "## Data type:             sidescan\n");
		if (linear_ss_tot)
			mb_gmt_text_put(stfp, "## Averaging:             linear (10 log10 of the mean of 10^(value/10))\n");
		if (beammode == MBBACKANGLE_BEAMPATTERN_EMPIRICAL) {
			output_table(verbose, API, stfp, 0, ntotavg, time_d_totavg, nangles, angle_max, dangle, symmetry, nmeantotss, meantotss,
			             sigmatotss, linear_ss_tot ? lintotss : NULL, &error);
		}
		else if (beammode == MBBACKANGLE_BEAMPATTERN_SIDESCAN) {
			output_model(verbose, API, stfp, ssbeamwidth, ssdepression, ref_angle, 0, ntotavg, time_d_totavg, altitude_totavg, nangles,
			             angle_max, dangle, symmetry, nmeantotss, meantotss, sigmatotss, linear_ss_tot ? lintotss : NULL, &error);
		}
		mb_gmt_text_end(stfp);
	}

	/* write the angular response of the whole run and close its file */
	if (response_on) {
		if (amplitude_on)
			mbba_response_write(rfp, 0, "total", read_file, NULL, angle_max, dangle, &response_amp_tot, &response_window_tot);
		if (sidescan_on)
			mbba_response_write(rfp, 1, "total", read_file, NULL, angle_max, dangle, &response_ss_tot, &response_window_tot);
		fclose(rfp);
		rfp = NULL;
		mbba_response_free(verbose, &response_amp, &error);
		mbba_response_free(verbose, &response_ss, &error);
		mbba_response_free(verbose, &response_amp_tot, &error);
		mbba_response_free(verbose, &response_ss_tot, &error);
		if (verbose > 0)
			fprintf(stderr, "\nAngular response written to %s\n", response_file);
	}

	/* output information */
	if (error == MB_ERROR_NO_ERROR && verbose > 0) {
		fprintf(stderr, "\n%d total records processed\n", nrectot);
		if (amplitude_on) {
			fprintf(stderr, "%d total amplitude data processed\n", namptot);
			fprintf(stderr, "%d total aga tables written\n", ntabletot);
		}
		if (sidescan_on) {
			fprintf(stderr, "%d total sidescan data processed\n", nsstot);
			fprintf(stderr, "%d total sga tables written\n", ntabletot);
		}
	}

	/* deallocate memory used for data arrays */
	if (amplitude_on) {
		mb_freed(verbose, __FILE__, __LINE__, (void **)&nmeanamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&meanamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sigmaamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&nmeantotamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&meantotamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sigmatotamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&linamp, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&lintotamp, &error);
		if (gridamp) {
			mb_freed(verbose, __FILE__, __LINE__, (void **)&gridamphist, &error);
		}
	}
	if (sidescan_on) {
		mb_freed(verbose, __FILE__, __LINE__, (void **)&nmeanss, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&meanss, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sigmass, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&nmeantotss, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&meantotss, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&sigmatotss, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&linss, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&lintotss, &error);
		if (gridss) {
			mb_freed(verbose, __FILE__, __LINE__, (void **)&gridsshist, &error);
		}
	}
	if (grid.data != NULL) {
		mb_freed(verbose, __FILE__, __LINE__, (void **)&grid.data, &error);
	}
	if (bs_grid.data != NULL) {
		mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_grid.data, &error);
	}
	if (bs_pattern != NULL) {
		mb_pr_bspattern_free(verbose, bs_pattern, &error);
		mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_pattern, &error);
	}
	mb_pr_ctd_free(verbose, &bs_ctd, &error);

	/* check memory */
	if (verbose >= 4)
		status = mb_memory_list(verbose, &error);

	if (verbose >= 2) {
		GMT_Report(API, GMT_MSG_NORMAL, "\ndbg2  Program <%s> completed\n", program_name);
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2  Ending status:\n");
		GMT_Report(API, GMT_MSG_NORMAL, "dbg2       status:  %d\n", status);
	}

	if (verbose > 0)
		fprintf(stderr, "\n");

	if (T) {
		const int output_failed = mb_gmt_text_end(T);
		T = NULL;
		if (output_failed) Return(GMT_RUNTIME_ERROR);
	}

	/* The program exits with MBIO's error; as a module that is a GMT error code, never an MBIO one.
	   The end of the data (EOF) is how every read finishes, not an error. */
	if (error > MB_ERROR_NO_ERROR && error != MB_ERROR_EOF) {
		char *message;
		mb_error(verbose, error, &message);
		GMT_Report(API, GMT_MSG_ERROR, "%s\n", message);
		Return(GMT_RUNTIME_ERROR);
	}
	Return(GMT_NOERROR);
}
/*--------------------------------------------------------------------*/
