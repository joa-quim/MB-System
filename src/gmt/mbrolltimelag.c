/*--------------------------------------------------------------------
 *    The MB-system:	mbrolltimelag.c	11/10/2005
 *
 *    Copyright (c) 2005-2025 by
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
 * MBrolltimelag extracts the roll time series and the apparent bottom
 * slope (linear fit to unflagged soundings for each ping) time series
 * from swath data, and then calculates the cross correlation between
 * the roll and the slope minus roll for a specified set of time lags.
 * The suite of cross correlation calculations are made for each
 * successive npings pings (default = 100) in each swath file. The
 * results are output to files, and cross correlation plots are
 * generated.
 *
 * Author:	D. W. Caress
 * Date:	November 11, 2005
 */
/*
 * GMT-module port of src/utilities/mbrolltimelag.cc: options from GMT's option list (long options
 * through module_kw, lower-case aliases kept), main() becomes GMT_mbrolltimelag() and every exit() a
 * Return() with a GMT error code. Its results are the program's own files.
 */

#define THIS_MODULE_NAME "mbrolltimelag"
#define THIS_MODULE_LIB "mbsystem"
#define THIS_MODULE_PURPOSE "Estimate the roll time lag from swath bathymetry"
/* Primary input is the swath file or datalist given with -I; results are written to files by the module itself. */
#define THIS_MODULE_KEYS "ID{"
#define THIS_MODULE_NEEDS ""
#define THIS_MODULE_OPTIONS "->V"

#include "gmt_dev.h"
#include "mb_gmt_compat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _MSC_VER
#include "unistd_w.h"
#else
#include <unistd.h>
#endif
#include "mb_define.h"

#include "mb_format.h"
#include "mb_status.h"

/* One shell word for system() or popen(): the text quoted, or the text itself
   if it cannot be quoted */
static const char *shell_word(const char *text, char *out, size_t size) {
  return mb_shell_quote(text, out, size) != NULL ? out : text;
}

enum { MBRTL_ALLOC_CHUNK = 1000 };

static const char program_name[] = "MBrolltimelag";
static const char help_message[] =
    "MBrolltimelag extracts the roll time series and the apparent\n"
    "bottom slope time series from swath data, and then calculates\n"
    "the cross correlation between the roll and the slope minus roll\n"
    "for a specified set of time lags.";
static const char usage_message[] =
    "mbrolltimelag\n"
    "\t--correlation-threshold=value {-Cvalue}\n"
    "\t--format=format_id {-Fformat_id}\n"
    "\t--help {-H}\n"
    "\t--input=swathdata {-Iswathdata}\n"
    "\t--lag-range=nlag/lagmin/lagmax {-Tnlag/lagmin/lagmax}\n"
    "\t--nav-channel=navchannel {-Snavchannel}\n"
    "\t--npings=nping {-Nnping}\n"
    "\t--output=outputname {-Ooutputname}\n"
    "\t--roll-source=rollsource {-Krollsource}\n"
    "\t--verbose {-V}\n\n";

/*--------------------------------------------------------------------*/


/* --- GMT front end ---------------------------------------------------- */

/* Translation table from the program's long options to its short ones (each one has a short twin) */
static struct GMT_KEYWORD_DICTIONARY module_kw[] = {
	/* separator, short_option, long_option, short_directives, long_directives, short_modifiers, long_modifiers, transproc_mask */
	{ 0, 'v', "verbose",               "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'H', "help",                  "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'C', "correlation-threshold", "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'F', "format",                "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'I', "input",                 "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'T', "lag-range",             "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'S', "nav-channel",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'N', "npings",                "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'O', "output",                "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'K', "roll-source",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, '\0', "", "", "", "", "", 0 }  /* End of list marked with empty option and strings */
};

static int usage(struct GMTAPI_CTRL *API, int level) {
	gmt_show_name_and_purpose(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_PURPOSE);
	if (level == GMT_MODULE_PURPOSE) return GMT_NOERROR;
	GMT_Message(API, GMT_TIME_NONE, "usage: %s\n", usage_message);
	if (level == GMT_SYNOPSIS) return GMT_MODULE_SYNOPSIS;
	GMT_Message(API, GMT_TIME_NONE, "%s\n", help_message);
	GMT_Message(API, GMT_TIME_NONE, "Every option also has the program's lower-case and long forms.\n");
	GMT_Option(API, "V,.");
	return GMT_MODULE_USAGE;
}

#define bailout(code) { gmt_M_free_options(mode); return code; }
#define Return(code) { gmt_end_module(GMT, GMT_cpy); bailout(code); }
EXTERN_MSC int GMT_mbrolltimelag(void *V_API, int mode, void *args);

/*--------------------------------------------------------------------*/

int GMT_mbrolltimelag(void *V_API, int mode, void *args) {
	struct GMTAPI_CTRL *API = gmt_get_api_ptr(V_API);
	struct GMT_CTRL *GMT = NULL, *GMT_cpy = NULL;
	struct GMT_OPTION *options = NULL;
	int gmt_error;

	if (API == NULL) return GMT_NOT_A_SESSION;
	if (mode == GMT_MODULE_PURPOSE) return usage(API, GMT_MODULE_PURPOSE);
	options = GMT_Create_Options(API, mode, args);
	if (API->error) return API->error;
	/* 1: no options is a valid run -- the program then works on ./datalist.mb-1 */
	if ((gmt_error = gmt_report_usage(API, options, 1, usage)) != GMT_NOERROR) bailout(gmt_error);
	if ((GMT = gmt_init_module(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_KEYS,
	                           THIS_MODULE_NEEDS, module_kw, &options, &GMT_cpy)) == NULL) bailout(API->error);
	if (GMT_Parse_Common(API, THIS_MODULE_OPTIONS, options)) Return(API->error);

	int verbose = 0;
	double rthreshold = 0.9;
	int format = 0;
	int kind = MB_DATA_DATA;
	int npings = 100;
	char outroot[MB_PATH_MAXLINE];
	bool outroot_defined = false;
	int navchannel = 1;
	int nlag = 41;
	double lagstart = -2.0;
	double lagend = 2.0;

	char swathdata[MB_PATH_MAXLINE];
	strcpy(swathdata, "datalist.mb-1");

	{
		bool errflg = false;
		bool help = false;
		/* the program's options from GMT's option list (long options come in as their short twins
		   through module_kw; lower-case aliases kept) */
		for (struct GMT_OPTION *opt = options; opt; opt = opt->next)
			switch (opt->option) {
			case 'H':
			case 'h':
				help = true;
				break;
			case 'V':
			case 'v':
				verbose++;
				break;
			case 'C':
			case 'c':
				sscanf(opt->arg, "%lf", &rthreshold);
				break;
			case 'F':
			case 'f':
				sscanf(opt->arg, "%d", &format);
				break;
			case 'I':
			case 'i':
				snprintf(swathdata, sizeof(swathdata), "%s", opt->arg);
				break;
			case 'K':
			case 'k':
				sscanf(opt->arg, "%d", &kind);
				break;
			case 'N':
			case 'n':
				sscanf(opt->arg, "%d", &npings);
				break;
			case 'O':
			case 'o':
				snprintf(outroot, sizeof(outroot), "%s", opt->arg);
				outroot_defined = true;
				break;
			case 'S':
			case 's':
				sscanf(opt->arg, "%d", &navchannel);
				if (navchannel > 0)
					kind = MB_DATA_NONE;
				break;
			case 'T':
			case 't':
				sscanf(opt->arg, "%d/%lf/%lf", &nlag, &lagstart, &lagend);
				break;
			default:
				errflg |= (gmt_default_option_error(GMT, opt) != 0);
				break;
			}

		if (errflg)
			Return(GMT_PARSE_ERROR);

		if (verbose == 1 || help) {
			fprintf(stderr, "\nProgram %s\n", program_name);
			fprintf(stderr, "MB-system Version %s\n", MB_VERSION);
		}

		if (verbose >= 2) {
			fprintf(stderr, "\ndbg2  Program <%s>\n", program_name);
			fprintf(stderr, "dbg2  MB-system Version %s\n", MB_VERSION);
			fprintf(stderr, "dbg2  Control Parameters:\n");
			fprintf(stderr, "dbg2       verbose:         %d\n", verbose);
			fprintf(stderr, "dbg2       help:            %d\n", help);
			fprintf(stderr, "dbg2       format:          %d\n", format);
			fprintf(stderr, "dbg2       rthreshold:      %f\n", rthreshold);
			fprintf(stderr, "dbg2       swathdata:       %s\n", swathdata);
			fprintf(stderr, "dbg2       npings:          %d\n", npings);
			fprintf(stderr, "dbg2       nlag:            %d\n", nlag);
			fprintf(stderr, "dbg2       lagstart:        %f\n", lagstart);
			fprintf(stderr, "dbg2       lagend:          %f\n", lagend);
			fprintf(stderr, "dbg2       navchannel:      %d\n", navchannel);
			fprintf(stderr, "dbg2       kind:            %d\n", kind);
		}

		if (help)
			Return(usage(API, GMT_USAGE));
	}

	int error = MB_ERROR_NO_ERROR;

	/* get format if required */
	{
		int formatguess = 0;
		char swathroot[MB_PATH_MAXLINE];
		mb_get_format(verbose, swathdata, swathroot, &formatguess, &error);
		if (format == 0)
			format = formatguess;
		if (!outroot_defined)
			strcpy(outroot, swathroot);
        }

	/* determine whether to read one file or a list of files */
	const bool read_datalist = format < 0;
	bool read_data = false;

	/* get time lag step */
	const double lagstep = (lagend - lagstart) / (nlag - 1);

	// TODO(schwehr): Why realloc?
	double *rr = NULL;  // cross correlation parameters
	int status = mb_reallocd(verbose, __FILE__, __LINE__, nlag * sizeof(double), (void **)&rr, &error);

	int *timelaghistogram = NULL;
	status &= mb_reallocd(verbose, __FILE__, __LINE__, nlag * sizeof(int), (void **)&timelaghistogram, &error);

	if (status != MB_SUCCESS) {
		fprintf(stderr, "\nUnable to allocate cross correlation arrays for nlag=%d\n", nlag);
		fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_MEMORY_ERROR);
	}

	if (verbose > 0) {
		fprintf(stderr, "Program %s parameters:\n", program_name);
		fprintf(stderr, "  Input:                           %s\n", swathdata);
		fprintf(stderr, "  Format:                          %d\n", format);
		fprintf(stderr, "  Number of pings per estimate:    %d\n", npings);
		fprintf(stderr, "  Number of time lag calculations: %d\n", nlag);
		fprintf(stderr, "  Start time lag reported:         %f\n", lagstart);
		fprintf(stderr, "  End time lag reported:           %f\n", lagend);
		fprintf(stderr, "  Time lag step:                   %f\n", lagstep);
	}

	/* first get roll data from the entire swathdata (which can be a datalist ) */
	char cmdfile[10*MB_PATH_MAXLINE];
	char qa[2 * MB_PATH_MAXLINE + 2];
	char qb[2 * MB_PATH_MAXLINE + 2];
	if (kind > MB_DATA_NONE)
		snprintf(cmdfile, sizeof(cmdfile), "mbnavlist -I%s -F%d -K%d -OMR", shell_word(swathdata, qa, sizeof(qa)), format, kind);
	else
		snprintf(cmdfile, sizeof(cmdfile), "mbnavlist -I%s -F%d -N%d -OMR", shell_word(swathdata, qa, sizeof(qa)), format, navchannel);
	fprintf(stderr, "\nRunning %s...\n", cmdfile);

	int nroll = 0;
	int nroll_alloc = 0;
	double *roll_time_d = NULL;
	double *roll_roll = NULL;
	FILE *fp = popen(cmdfile, "r");
	double time_d;
	double roll;
  int nscan;
  while ((nscan = fscanf(fp, "%lf %lf", &time_d, &roll)) == 2) {
		if (nroll >= nroll_alloc) {
			nroll_alloc += MBRTL_ALLOC_CHUNK;
			status &= mb_reallocd(verbose, __FILE__, __LINE__, nroll_alloc * sizeof(double), (void **)&roll_time_d, &error);
			status &= mb_reallocd(verbose, __FILE__, __LINE__, nroll_alloc * sizeof(double), (void **)&roll_roll, &error);
			if (status != MB_SUCCESS) {
				fprintf(stderr, "\nUnable to allocate roll data arrays\n");
				fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
				Return(GMT_MEMORY_ERROR);
			}
		}
		if (nroll == 0 || time_d > roll_time_d[nroll - 1]) {
			roll_time_d[nroll] = time_d;
			roll_roll[nroll] = roll;
			nroll++;
		}
  }
	pclose(fp);
	fprintf(stderr, "%d roll data read from %s\n", nroll, swathdata);

	/* open total cross correlation file */
	char xcorfiletot[MB_PATH_MAXLINE+10];
	FILE *fpt = NULL;
	if (read_datalist) {
		snprintf(xcorfiletot, sizeof(xcorfiletot), "%s_xcorr.txt", outroot);
		if ((fpt = fopen(xcorfiletot, "w")) == NULL) {
			fprintf(stderr, "\nUnable to open cross correlation output: %s\n", xcorfiletot);
			fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}
	}

	/* open time lag estimate file */
	char estimatefile[MB_PATH_MAXLINE+20];
	snprintf(estimatefile, sizeof(estimatefile), "%s_timelagest.txt", outroot);
	FILE *fpe = fopen(estimatefile, "w");
	if (fpe == NULL) {
		fprintf(stderr, "\nUnable to open estimate output: %s\n", estimatefile);
		fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_ERROR_ON_FOPEN);
	}

	/* open time lag histogram file */
	char histfile[MB_PATH_MAXLINE+20];
	snprintf(histfile, sizeof(histfile), "%s_timelaghist.txt", outroot);
	FILE *fph = fopen(histfile, "w");
	if (fph == NULL) {
		fprintf(stderr, "\nUnable to open histogram output: %s\n", histfile);
		fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_ERROR_ON_FOPEN);
	}

	/* open time lag model file */
	char modelfile[MB_PATH_MAXLINE+20];
	snprintf(modelfile, sizeof(modelfile), "%s_timelagmodel.txt", outroot);
	FILE *fpm = fopen(modelfile, "w");
	if (fpm == NULL) {
		fprintf(stderr, "\nUnable to open time lag model output: %s\n", modelfile);
		fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
		Return(GMT_ERROR_ON_FOPEN);
	}

	/* open file list */
	void *datalist;
	char swathfile[MB_PATH_MAXLINE];
	char dfile[MB_PATH_MAXLINE];
	if (read_datalist) {
		const int look_processed = MB_DATALIST_LOOK_UNSET;
		if (mb_datalist_open(verbose, &datalist, swathdata, look_processed, &error) != MB_SUCCESS) {
			fprintf(stderr, "\nUnable to open data list file: %s\n", swathdata);
			fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}
		double file_weight;
		read_data = mb_datalist_read(verbose, datalist, swathfile, dfile, &format, &file_weight, &error) == MB_SUCCESS;
	} else {
		/* else copy single filename to be read */
		strcpy(swathfile, swathdata);
		read_data = true;
	}

	/* slope data */
	int nslopetot = 0;
	int nslope_alloc = 0;
	double *slope_time_d = NULL;
	double *slope_slope = NULL;
	double *slope_roll = NULL;

	double slope;
	double timelag;
	double sumsloperoll;
	double sumslopesq;
	double sumrollsq;
	double slopeminusmean;
	double rollminusmean;
	double r;
	// double sum_x = 0.0;
	// double sum_y = 0.0;
	// double sum_xy = 0.0;
	// double sum_x2 = 0.0;
	// double sum_y2 = 0.0;

	int nrollmean;
	double rollmean;
	double slopemean;

	int nestimate = 0;
	int nmodel = 0;

	int nr;
	double rollint;

	int peakk = 0;
	double peakr = 0.0;
	double peaktimelag = 0.0;
	double maxr = 0.0;
	double maxtimelag = 0.0;

	/* loop over all files to be read */
	while (read_data) {
		nestimate = 0;
		int nslope = 0;
		double time_d_avg = 0.0;
		snprintf(cmdfile, sizeof(cmdfile), "mblist -I%s -F%d -OMAR -Q", shell_word(swathfile, qa, sizeof(qa)), format);
		fprintf(stderr, "\nRunning %s...\n", cmdfile);
		fp = popen(cmdfile, "r");
		while ((nscan = fscanf(fp, "%lf %lf %lf", &time_d, &slope, &roll)) == 3) {
			if (nslope >= nslope_alloc) {
				nslope_alloc += MBRTL_ALLOC_CHUNK;
				status &= mb_reallocd(verbose, __FILE__, __LINE__, nslope_alloc * sizeof(double), (void **)&slope_time_d, &error);
				status &= mb_reallocd(verbose, __FILE__, __LINE__, nslope_alloc * sizeof(double), (void **)&slope_slope, &error);
				status &= mb_reallocd(verbose, __FILE__, __LINE__, nslope_alloc * sizeof(double), (void **)&slope_roll, &error);
				if (status != MB_SUCCESS) {
					fprintf(stderr, "\nUnable to allocate slope data arrays\n");
					fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
					Return(GMT_MEMORY_ERROR);
				}
			}
			if (nslope == 0 || time_d > slope_time_d[nslope - 1]) {
				slope_time_d[nslope] = time_d;
				time_d_avg += time_d;
				slope_slope[nslope] = roll - slope;
				slope_roll[nslope] = roll;
				nslope++;
			}
		}
		pclose(fp);
		nslopetot += nslope;
		if (nslope > 0)
			time_d_avg /= nslope;
		fprintf(stderr, "%d slope data read from %s\n", nslope, swathfile);

		/* open time lag histogram file */
		char fhistfile[MB_PATH_MAXLINE+20];
		snprintf(fhistfile, sizeof(fhistfile), "%s_timelaghist.txt", swathfile);
		FILE *fpf = fopen(fhistfile, "w");
		if (fpf == NULL) {
			fprintf(stderr, "\nUnable to open histogram output: %s\n", fhistfile);
			fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}

		/* open cross correlation file */
		char xcorfile[MB_PATH_MAXLINE+20];
		snprintf(xcorfile, sizeof(xcorfile), "%s_xcorr.txt", swathfile);
		FILE *fpx = fopen(xcorfile, "w");
		if (fpx == NULL) {
			fprintf(stderr, "\nUnable to open cross correlation output: %s\n", xcorfile);
			fprintf(stderr, "\nProgram <%s> Terminated\n", program_name);
			Return(GMT_ERROR_ON_FOPEN);
		}

		/* initialize time lag histogram */
		for (int k = 0; k < nlag; k++) {
			timelaghistogram[k] = 0;
		}

		/* now do cross correlation calculations */
		for (int i = 0; i < nslope / npings; i++) {
			/* get ping range in this chunk */
			const int j0 = i * npings;
			const int j1 = j0 + npings - 1;

			/* get mean slope in this chunk */
			slopemean = 0.0;
			for (int j = j0; j <= j1; j++) {
				slopemean += slope_slope[j];
			}
			slopemean /= npings;

			/* get mean roll in this chunk */
			rollmean = 0.0;
			nrollmean = 0;
			for (int j = 0; j < nroll; j++) {
				if ((roll_time_d[j] >= slope_time_d[j0] + lagstart) && (roll_time_d[j] <= slope_time_d[j1] + lagend)) {
					rollmean += roll_roll[j];
					nrollmean++;
				}
			}

			if (nrollmean > 0) {
				rollmean /= nrollmean;

				/* calculate cross correlation for the specified time lags */
				fprintf(fpx, ">\n");
				if (fpt != NULL)
					fprintf(fpt, ">\n");
				for (int k = 0; k < nlag; k++) {
					timelag = lagstart + k * lagstep;
					sumsloperoll = 0.0;
					sumslopesq = 0.0;
					sumrollsq = 0.0;
					nr = 0;

					for (int j = j0; j <= j1; j++) {
						/* interpolate lagged roll value */
						bool found = false;
						time_d = slope_time_d[j] + timelag;
						for (int l = nr; l < nroll - 1 && !found; l++) {
							if (time_d >= roll_time_d[l] && time_d <= roll_time_d[l + 1]) {
								nr = l;
								found = true;
							}
						}
						if (!found && time_d < roll_time_d[0]) {
							rollint = roll_roll[0];
						}
						else if (!found && time_d > roll_time_d[nroll - 1]) {
							rollint = roll_roll[nroll - 1];
						}
						else {
							rollint = roll_roll[nr] + (roll_roll[nr + 1] - roll_roll[nr]) * (time_d - roll_time_d[nr]) /
							                              (roll_time_d[nr + 1] - roll_time_d[nr]);
						}

						/* add to sums */
						slopeminusmean = (slope_slope[j] - slopemean);
						rollminusmean = (rollint - rollmean);
						sumslopesq += slopeminusmean * slopeminusmean;
						sumrollsq += rollminusmean * rollminusmean;
						sumsloperoll += slopeminusmean * rollminusmean;
					}

					if (sumslopesq > 0.0 && sumrollsq > 0.0)
						r = sumsloperoll / sqrt(sumslopesq) / sqrt(sumrollsq);
					else
						r = 0.0;
					rr[k] = r;

					/* output results */
					fprintf(fpx, "%5.3f %5.3f \n", timelag, r);
					if (fpt != NULL)
						fprintf(fpt, "%5.3f %5.3f \n", timelag, r);
				}

				/* get max and closest peak cross correlations */
				maxr = 0.0;
				peakr = 0.0;
				peaktimelag = 0.0;
				for (int k = 0; k < nlag; k++) {
					timelag = lagstart + k * lagstep;
					if (timelag >= lagstart && timelag <= lagend) {
						if (rr[k] > maxr) {
							maxr = rr[k];
							maxtimelag = timelag;
						}
						if (k == 0) {
							peakk = k;
							peakr = rr[k];
							peaktimelag = timelag;
						}
						else if (k < nlag - 1 && rr[k] > 0.0 && rr[k] > rr[k - 1] && rr[k] > rr[k + 1] &&
						         (peaktimelag == lagstart || rr[k] > peakr)) {
							peakk = k;
							peakr = rr[k];
							peaktimelag = timelag;
						}
						else if (k == nlag - 1 && peaktimelag == lagstart && rr[k] > peakr) {
							peakk = k;
							peakr = rr[k];
							peaktimelag = timelag;
						}
					}
				}
			}

			/* print out best correlated time lag estimates */
			if (peakr > rthreshold) {
				timelaghistogram[peakk]++;

				/* augment histogram */
				fprintf(fpe, "%10.3f %6.3f\n", slope_time_d[(j0 + j1) / 2], peaktimelag);
				fprintf(fpf, "%6.3f\n", peaktimelag);
				fprintf(fph, "%6.3f\n", peaktimelag);
				// sum_x += slope_time_d[(j0 + j1) / 2];
				// sum_y += peaktimelag;
				// sum_xy += slope_time_d[(j0 + j1) / 2] * peaktimelag;
				// sum_x2 += slope_time_d[(j0 + j1) / 2] * slope_time_d[(j0 + j1) / 2];
				// sum_y2 += peaktimelag * peaktimelag;
				nestimate++;
			}

			/* print out max and closest peak cross correlations */
			if (verbose > 0) {
				fprintf(stderr, "cross correlation pings %5d - %5d: max: %6.3f %5.3f  peak: %6.3f %5.3f\n", j0, j1, maxtimelag,
				        maxr, peaktimelag, peakr);
			}
		}

		/* close cross correlation and histogram files */
		fclose(fpx);
		fclose(fpf);

		/* generate plot shellscript for cross correlation file */
		snprintf(cmdfile, sizeof(cmdfile), "mbm_xyplot -I%s -N", shell_word(xcorfile, qa, sizeof(qa)));
		fprintf(stderr, "Running: %s...\n", cmdfile);
		/* int shellstatus = */ system(cmdfile);

		/* generate plot shellscript for time lag histogram */
		snprintf(cmdfile, sizeof(cmdfile), "mbm_histplot -I%s -C%g -L\"Frequency Histogram of %s:Time Lag (sec):Frequency:\"",
		        shell_word(fhistfile, qa, sizeof(qa)), lagstep,
		        swathfile);
		fprintf(stderr, "Running: %s...\n", cmdfile);
		/* int shellstatus = */ system(cmdfile);

		/* output peak time lag */
		peakk = 0;
		int peakkmax = 0;
		int peakksum = 0;
		timelag = 0.0;
		for (int k = 0; k < nlag; k++) {
			if (timelaghistogram[k] > peakkmax) {
				peakkmax = timelaghistogram[k];
				peakk = k;
			}
			peakksum += timelaghistogram[k];
		}
		if (nslope > 0 && peakksum > 0 && peakkmax > 1 && peakkmax > peakksum / 5) {
			timelag = lagstart + peakk * lagstep;
			fprintf(fpm, "%f %f\n", time_d_avg, timelag);
			nmodel++;
			fprintf(stderr, "Time lag model point: %f %f | nslope:%d peakksum:%d peakkmax:%d\n", time_d_avg, timelag, nslope,
			        peakksum, peakkmax);
		}
		else {
			if (peakkmax > 0)
				timelag = lagstart + peakk * lagstep;
			fprintf(stderr, "Time lag model point: %f %f | nslope:%d peakksum:%d peakkmax:%d | REJECTED\n", time_d_avg, timelag,
			        nslope, peakksum, peakkmax);
		}

		/* figure out whether and what to read next */
		if (read_datalist) {
			double file_weight;
			read_data = mb_datalist_read(verbose, datalist, swathfile, dfile, &format, &file_weight, &error) == MB_SUCCESS;
		} else {
			read_data = false;
		}

		/* end loop over files in list */
	}
	if (read_datalist) {
		mb_datalist_close(verbose, &datalist, &error);
		fclose(fpt);
	}

	fclose(fpe);
	fclose(fph);
	fclose(fpm);

	/* generate plot shellscript for cross correlation file */
	if (read_datalist) {
		snprintf(cmdfile, sizeof(cmdfile), "mbm_xyplot -I%s -N -L\"Roll Correlation With Acrosstrack Slope:Time Lag (sec):Correlation:\"",
		        shell_word(xcorfiletot, qa, sizeof(qa)));
		fprintf(stderr, "Running: %s...\n", cmdfile);
		/* int shellstatus = */ system(cmdfile);
	}

	/* generate plot shellscript for time lag histogram */
	snprintf(cmdfile, sizeof(cmdfile), "mbm_histplot -I%s -C%g -L\"Frequency Histogram of %s:Time Lag (sec):Frequency:\"",
	        shell_word(histfile, qa, sizeof(qa)), lagstep,
	        swathdata);
	fprintf(stderr, "Running: %s...\n", cmdfile);
	/* int shellstatus = */ system(cmdfile);

	/* generate plot shellscript for time lag model if it exists */
	if (nmodel > 1 || nestimate > 1) {
		// const double mmm = (nestimate * sum_xy - sum_x * sum_y) / (nestimate * sum_x2 - sum_x * sum_x);
		// const double bbb = (sum_y - mmm * sum_x) / nestimate; */

		const char *qmodel = shell_word(modelfile, qa, sizeof(qa));
		snprintf(cmdfile, sizeof(cmdfile), "mbm_xyplot -I%s -ISc0.05:%s -I%s -ISc0.1:%s -L\"Time lag model of %s:Time (sec):Time Lag (sec):\"",
		        qmodel, shell_word(estimatefile, qb, sizeof(qb)), qmodel, qmodel, swathdata);
		fprintf(stderr, "Running: %s...\n", cmdfile);
		/* shellstatus = */ system(cmdfile);
	}

	/* deallocate memory for data arrays */
	mb_freed(verbose, __FILE__, __LINE__, (void **)&slope_time_d, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&slope_slope, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&slope_roll, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&roll_time_d, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&roll_roll, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&rr, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&timelaghistogram, &error);

	/* check memory */
	if (verbose >= 4)
		status &= mb_memory_list(verbose, &error);

	/* give the statistics */
	if (verbose >= 1) {
		fprintf(stderr, "\n%d input roll records\n", nroll);
		fprintf(stderr, "%d input slope\n", nslopetot);
	}

	if (status == MB_FAILURE) {
		fprintf(stderr, "WARNING: status is MB_FAILURE\n");
	}

	/* The program exits with MBIO's error; as a module that is a GMT error code, never an MBIO one */
	if (error != MB_ERROR_NO_ERROR) {
		char *message;
		mb_error(verbose, error, &message);
		GMT_Report(API, GMT_MSG_ERROR, "%s\n", message);
		Return(GMT_RUNTIME_ERROR);
	}
	Return(GMT_NOERROR);
}
/*--------------------------------------------------------------------*/
