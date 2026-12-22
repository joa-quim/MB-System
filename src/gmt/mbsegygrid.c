/*--------------------------------------------------------------------
 *    The MB-system:	mbsegygrid.c	6/12/2004
 *
 *    Copyright (c) 2004-2025 by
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
 * mbsegygrid inserts trace data from segy data files into a grid in
 * which the y-axis is some measure of trace number, range, or distance
 * along a profile, and the y-axis is time..
 *
 * Author:	D. W. Caress
 * Date:	June 12, 2004
 */
/*
 * GMT-module port of src/utilities/mbsegygrid.cc: options from GMT's option list (long options
 * through module_kw, lower-case aliases kept), main() becomes GMT_mbsegygrid() and every exit() a
 * Return() with a GMT error code. Its results are the program's own files; its messages go to stderr.
 */

#define THIS_MODULE_NAME "mbsegygrid"
#define THIS_MODULE_LIB "mbsystem"
#define THIS_MODULE_PURPOSE "Grid trace data from segy files"
/* Primary input is the segy file given with -I; the grid is written by the module itself. */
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
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _MSC_VER
#include "unistd_w.h"
#else
#include <unistd.h>
#endif

#include "mb_aux.h"
#include "mb_define.h"
#include "mb_format.h"
#include "mb_segy.h"
#include "mb_status.h"
#include "mb_gmt_opts.h"

/* One shell word for system() or popen(): the text quoted, or the text itself
   if it cannot be quoted (as before quoting was added) */
static const char *shell_word(const char *text, char *out, size_t size) {
  return mb_shell_quote(text, out, size) != NULL ? out : text;
}

typedef enum {
    MBSEGYGRID_USESHOT = 0,
    MBSEGYGRID_USECMP = 1,
    MBSEGYGRID_USESHOTONLY = 2,
} useshot_t;
typedef enum {
    MBSEGYGRID_PLOTBYTRACENUMBER = 0,
    MBSEGYGRID_PLOTBYDISTANCE = 1,
} plotby_t;
typedef enum {
    MBSEGYGRID_WINDOW_OFF = 0,
    MBSEGYGRID_WINDOW_ON = 1,
    MBSEGYGRID_WINDOW_SEAFLOOR = 2,
    MBSEGYGRID_WINDOW_DEPTH = 3,
} windowmode_t;
typedef enum {
    MBSEGYGRID_GAIN_OFF = 0,
    MBSEGYGRID_GAIN_TZERO = 1,
    MBSEGYGRID_GAIN_SEAFLOOR = 2,
    MBSEGYGRID_GAIN_AGCSEAFLOOR = 3,
} gainmode_t;
typedef enum {
    MBSEGYGRID_GEOMETRY_VERTICAL = 0,
    MBSEGYGRID_GEOMETRY_REAL = 1,
} geometrymode_t;
typedef enum {
    MBSEGYGRID_FILTER_OFF = 0,
    MBSEGYGRID_FILTER_COSINE = 1,
} filtermode_t;

/* output stream for basic stuff (stdout if verbose <= 1,
    stderr if verbose > 1) */
static FILE *outfp;

static const char program_name[] = "MBsegygrid";
static const char help_message[] =
    "MBsegygrid grids trace data from segy data files.";
static const char usage_message[] =
    "MBsegygrid -Ifile -Oroot\n"
    "\t--agc=agcmaxvalue/agcwindow {-Bagcmaxvalue/agcwindow}\n"
    "\t--decimation=decimatex/decimatey {-Ddecimatex/decimatey}\n"
    "\t--distance-plot=distancebin/startlon/endlon/startlat/endlat {-Rdistancebin/startlon/endlon/startlat/endlat}\n"
    "\t--filter=filtermode/filterwindow {-Ffiltermode/filterwindow}\n"
    "\t--gain=gainmode/gain[/gainwindow[/gaindelay]] {-Ggainmode/gain[/gainwindow[/gaindelay]]}\n"
    "\t--geometry=geometrymode {-Cgeometrymode}\n"
    "\t--help {-H}\n"
    "\t--input=file {-Ifile}\n"
    "\t--output=fileroot {-Ofileroot}\n"
    "\t--scale-to-distance=shotscale/timescale {-Ashotscale/timescale}\n"
    "\t--time-sweep=timesweep[/timedelay] {-Ttimesweep[/timedelay]}\n"
    "\t--trace-mode=tracemode[/tracestart/traceend[/chanstart/chanend]] {-Stracemode[/tracestart/traceend[/chanstart/chanend]]}\n"
    "\t--verbose {-V}\n"
    "\t--window=windowmode/windowstart/windowend {-Wwindowmode/windowstart/windowend}\n\n";

/*--------------------------------------------------------------------*/
/*
 * function get_segy_limits gets info for default segy gridding
 */
static int get_segy_limits(int verbose, char *segyfile, int *tracemode, int *tracestart, int *traceend, int *chanstart, int *chanend,
                    double *timesweep, double *timedelay, double *startlon, double *startlat, double *endlon, double *endlat,
                    int *error) {
	if (verbose >= 2) {
		fprintf(outfp, "\ndbg2  Function <%s> called\n", __func__);
		fprintf(outfp, "dbg2  Input arguments:\n");
		fprintf(outfp, "dbg2       verbose:    %d\n", verbose);
		fprintf(outfp, "dbg2       segyfile:   %s\n", segyfile);
	}

	/* set sinf filename */
	char sinffile[MB_PATH_MAXLINE] = "";
	snprintf(sinffile, sizeof(sinffile), "%s.sinf", segyfile);

	/* check status of segy and sinf file */
	int datmodtime = 0;
	int sinfmodtime = 0;
	struct stat file_status;
	int fstat = stat(segyfile, &file_status);
	if (fstat == 0 && (file_status.st_mode & S_IFMT) != S_IFDIR) {
		datmodtime = file_status.st_mtime;
	}
	fstat = stat(sinffile, &file_status);
	if (fstat == 0 && (file_status.st_mode & S_IFMT) != S_IFDIR) {
		sinfmodtime = file_status.st_mtime;
	}

	/* if sinf file is missing or out of date, make it */
	if (datmodtime > 0 && datmodtime > sinfmodtime) {
		if (verbose >= 1)
			fprintf(stderr, "\nGenerating sinf file for %s\n", segyfile);
		char qpath[2 * MB_PATH_MAXLINE + 2];
		char command[2 * MB_PATH_MAXLINE + 100] = "";
		snprintf(command, sizeof(command), "mbsegyinfo -I %s -O", shell_word(segyfile, qpath, sizeof(qpath)));
		/* int shellstatus = */ system(command);
	}

	double delay0 = 0.0;
	double delaydel = 0.0;
	/* zero: without a readable .sinf file nothing below sets them */
	int shot0 = 0;
	int shot1 = 0;
	int shottrace0 = 0;
	int shottrace1 = 0;
	int rp0 = 0;
	int rp1 = 0;
	int rpdel = 0;
	int rptrace0 = 0;
	int rptrace1 = 0;

	/* read sinf file if possible */
	snprintf(sinffile, sizeof(sinffile), "%s.sinf", segyfile);
	FILE *sfp = fopen(sinffile, "r");
	if (sfp != NULL) {
		/* read the sinf file */
		char line[MB_PATH_MAXLINE] = "";
		while (fgets(line, MB_PATH_MAXLINE, sfp) != NULL) {
			if (strncmp(line, "  Trace length (sec):", 21) == 0) {
				sscanf(line, "  Trace length (sec):%lf", timesweep);
			}
			else if (strncmp(line, "    Delay (sec):", 16) == 0) {
				double delay1 = 0.0;
				sscanf(line, "    Delay (sec): %lf %lf %lf", &delay0, &delay1, &delaydel);
			}
			else if (strncmp(line, "    Shot number:", 16) == 0) {
				int shotdel;
				sscanf(line, "    Shot number: %d %d %d", &shot0, &shot1, &shotdel);
			}
			else if (strncmp(line, "    Shot trace:", 15) == 0) {
				int shottracedel;
				sscanf(line, "    Shot trace: %d %d %d", &shottrace0, &shottrace1, &shottracedel);
			}
			else if (strncmp(line, "    RP number:", 14) == 0) {
				sscanf(line, "    RP number: %d %d %d", &rp0, &rp1, &rpdel);
			}
			else if (strncmp(line, "    RP trace:", 13) == 0) {
				int rptracedel;
				sscanf(line, "    RP trace: %d %d %d", &rptrace0, &rptrace1, &rptracedel);
			}
			else if (strncmp(line, "    Start Position:", 19) == 0) {
				sscanf(line, "    Start Position: Lon: %lf     Lat:   %lf", startlon, startlat);
			}
			else if (strncmp(line, "    End Position:", 17) == 0) {
				sscanf(line, "    End Position:   Lon: %lf     Lat:   %lf", endlon, endlat);
			}
		}
		fclose(sfp);
	}

	/* set the trace mode */
	if (rpdel > 1) {
		*tracemode = MBSEGYGRID_USECMP;
		*tracestart = rp0;
		*traceend = rp1;
		*chanstart = rptrace0;
		*chanend = rptrace1;
	}
	else {
		*tracemode = MBSEGYGRID_USESHOT;
		*tracestart = shot0;
		*traceend = shot1;
		*chanstart = shottrace0;
		*chanend = shottrace1;
	}

	/* set the sweep and delay */
	if (delaydel > 0.0) {
		*timesweep += delaydel;
	}
	*timedelay = delay0;

	const int status = MB_SUCCESS;

	if (verbose >= 2) {
		fprintf(outfp, "\ndbg2  MBIO function <%s> completed\n", __func__);
		fprintf(outfp, "dbg2  Return values:\n");
		fprintf(outfp, "dbg2       tracemode:  %d\n", *tracemode);
		fprintf(outfp, "dbg2       tracestart: %d\n", *tracestart);
		fprintf(outfp, "dbg2       traceend:   %d\n", *traceend);
		fprintf(outfp, "dbg2       chanstart:  %d\n", *chanstart);
		fprintf(outfp, "dbg2       chanend:    %d\n", *chanend);
		fprintf(outfp, "dbg2       timesweep:  %f\n", *timesweep);
		fprintf(outfp, "dbg2       timedelay:  %f\n", *timedelay);
		fprintf(outfp, "dbg2       startlon:   %f\n", *startlon);
		fprintf(outfp, "dbg2       startlat:   %f\n", *startlat);
		fprintf(outfp, "dbg2       endlon:     %f\n", *endlon);
		fprintf(outfp, "dbg2       endlat:     %f\n", *endlat);
		fprintf(outfp, "dbg2       error:      %d\n", *error);
		fprintf(outfp, "dbg2  Return status:\n");
		fprintf(outfp, "dbg2       status:     %d\n", status);
	}

	return (status);
}

/*--------------------------------------------------------------------*/


/* --- GMT front end ---------------------------------------------------- */

/* Translation table from the program's long options to its short ones (each one has a short twin) */
static struct GMT_KEYWORD_DICTIONARY module_kw[] = {
	/* separator, short_option, long_option, short_directives, long_directives, short_modifiers, long_modifiers, transproc_mask */
	{ 0, 'A', "scale-to-distance", "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'B', "agc",               "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'C', "geometry",          "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'D', "decimation",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'F', "filter",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'G', "gain",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'H', "help",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'I', "input",             "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'O', "output",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'R', "distance-plot",     "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'S', "trace-mode",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'T', "time-sweep",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'v', "verbose",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'W', "window",            "", "", "", "", GMT_TP_STANDARD },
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
EXTERN_MSC int GMT_mbsegygrid(void *V_API, int mode, void *args);

/*--------------------------------------------------------------------*/

int GMT_mbsegygrid(void *V_API, int mode, void *args) {
	struct GMTAPI_CTRL *API = gmt_get_api_ptr(V_API);
	struct GMT_CTRL *GMT = NULL, *GMT_cpy = NULL;
	struct GMT_OPTION *options = NULL;
	int gmt_error;

	if (API == NULL) return GMT_NOT_A_SESSION;
	if (mode == GMT_MODULE_PURPOSE) return usage(API, GMT_MODULE_PURPOSE);
	options = GMT_Create_Options(API, mode, args);
	if (API->error) return API->error;
	/* 1: no options is a run of the program, which reports the missing input itself */
	if ((gmt_error = gmt_report_usage(API, options, 1, usage)) != GMT_NOERROR) bailout(gmt_error);
	if ((GMT = gmt_init_module(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_KEYS,
	                           THIS_MODULE_NEEDS, module_kw, &options, &GMT_cpy)) == NULL) bailout(API->error);
	if (GMT_Parse_Common(API, THIS_MODULE_OPTIONS, options)) Return(API->error);

	int verbose = 0;
	int format;
	int pings;
	int lonflip;
	double bounds[4];
	int btime_i[7];
	int etime_i[7];
	double speedmin;
	double timegap;
	int status = mb_defaults(verbose, &format, &pings, &lonflip, bounds, btime_i, etime_i, &speedmin, &timegap);

	char segyfile[MB_PATH_MAXLINE] = "";
	double shotscale = 1.0;
	double timescale = 1.0;
	bool scale2distance = false;
	bool agcmode = false;
	double agcwindow = 0.0;
	double agcmaxvalue = 0.0;
	geometrymode_t geometrymode = MBSEGYGRID_GEOMETRY_VERTICAL;
	int decimatex = 1;
	int decimatey = 1;
	double filterwindow = 0.0;
	filtermode_t filtermode = MBSEGYGRID_FILTER_OFF;
	double gain = 0.0;
	gainmode_t gainmode = MBSEGYGRID_GAIN_OFF;
	double gainwindow = 0.0;
	double gaindelay = 0.0;
	char fileroot[MB_PATH_MAXLINE] = "";
	double distancebin = 1.0;
	double startlon = 0.0;
	double startlat = 0.0;
	double endlon = 0.0;
	double endlat = 0.0;
	plotby_t plotmode = MBSEGYGRID_PLOTBYTRACENUMBER;
	int tracestart = 0;
	int traceend = 0;
	int chanstart = 0;
	int chanend = -1;
	useshot_t tracemode = MBSEGYGRID_USESHOT;
	bool tracemode_set = false;
	double timesweep = 0.0;
	double timedelay = 0.0;
	double windowstart;
	double windowend;
	windowmode_t windowmode = MBSEGYGRID_WINDOW_OFF;

	/* process argument list */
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
			case 'A':
			case 'a':
			{
				const int n = sscanf(opt->arg, "%lf/%lf", &shotscale, &timescale);
				if (n == 2)
					scale2distance = true;
				break;
			}
			case 'B':
			case 'b':
			{
				const int n = sscanf(opt->arg, "%lf/%lf", &agcmaxvalue, &agcwindow);
				if (n < 2)
					agcwindow = 0.0;
				agcmode = true;
				break;
			}
			case 'C':
			case 'c':
			{
				int geometrymode_tmp;
				const int n = sscanf(opt->arg, "%d", &geometrymode_tmp);
				geometrymode = (geometrymode_t)geometrymode_tmp;  // TODO(schwehr): Range check
				if (n < 1)
					geometrymode = MBSEGYGRID_GEOMETRY_VERTICAL;
				break;
			}
			case 'D':
			case 'd':
				/* n = */ sscanf(opt->arg, "%d/%d", &decimatex, &decimatey);
				break;
			case 'F':
			case 'f':
			{
				int filtermode_tmp;
				/* n = */ sscanf(opt->arg, "%d/%lf", &filtermode_tmp, &filterwindow);
				filtermode = (filtermode_t)filtermode_tmp;  // TODO(schwehr): Range check
				break;
			}
			case 'G':
			case 'g':
			{
				int gainmode_tmp;
				const int n = sscanf(opt->arg, "%d/%lf/%lf/%lf", &gainmode_tmp, &gain, &gainwindow, &gaindelay);
				gainmode = (gainmode_t)gainmode_tmp;  // TODO(schwehr): Range check
				if (n < 4)
					gaindelay = 0.0;
				if (n < 3)
					gainwindow = 0.0;
				break;
			}
			case 'I':
			case 'i':
				snprintf(segyfile, sizeof(segyfile), "%s", opt->arg);
				break;
			case 'O':
			case 'o':
				snprintf(fileroot, sizeof(fileroot), "%s", opt->arg);
				break;
			case 'R':
			case 'r':
			{
				const int n = sscanf(opt->arg, "%lf/%lf/%lf/%lf/%lf", &distancebin, &startlon, &endlon, &startlat, &endlat);
				plotmode = MBSEGYGRID_PLOTBYDISTANCE;
				if (n < 1) {
					distancebin = 1.0;
				}
				if (n < 25) {
					startlon = 0.0;
					startlat = 0.0;
					endlon = 0.0;
					endlat = 0.0;
				}
				break;
			}
			case 'S':
			case 's':
			{
				int tracemode_tmp;
				const int n = sscanf(opt->arg, "%d/%d/%d/%d/%d", &tracemode_tmp, &tracestart, &traceend, &chanstart, &chanend);
				tracemode = (useshot_t)tracemode_tmp;  // TODO(schwehr): Range check.
				if (n < 5) {
					chanstart = 0;
					chanend = -1;
				}
				if (n < 3) {
					tracestart = 0;
					traceend = 0;
				}
				if (n < 1) {
					tracemode = MBSEGYGRID_USESHOT;
				}
				else {
					tracemode_set = true;
				}
				break;
			}
			case 'T':
			case 't':
			{
				const int n = sscanf(opt->arg, "%lf/%lf", &timesweep, &timedelay);
				if (n < 2)
					timedelay = 0.0;
				break;
			}
			case 'W':
			case 'w':
			{
				// TODO(schwehr): Check n to make sure all 3 parts are read.
				int windowmode_tmp;
				/* n = */ sscanf(opt->arg, "%d/%lf/%lf", &windowmode_tmp, &windowstart, &windowend);
				windowmode = (windowmode_t)windowmode_tmp;  // TODO(schwehr): Range check
				break;
			}
			default:
				errflg |= (gmt_default_option_error(GMT, opt) != 0);
				break;
			}

		/* The program's messages: on stdout below -V2 in the program, but as a module stdout is
		   data, and these are diagnostics. The results are the program's own files. */
		outfp = stderr;

		if (errflg)
			Return(GMT_PARSE_ERROR);

		if (verbose == 1 || help) {
			fprintf(outfp, "\nProgram %s\n", program_name);
			fprintf(outfp, "MB-system Version %s\n", MB_VERSION);
		}

		if (verbose >= 2) {
			fprintf(outfp, "\ndbg2  Program <%s>\n", program_name);
			fprintf(outfp, "dbg2  MB-system Version %s\n", MB_VERSION);
			fprintf(outfp, "dbg2  Control Parameters:\n");
			fprintf(outfp, "dbg2       verbose:        %d\n", verbose);
			fprintf(outfp, "dbg2       help:           %d\n", help);
			fprintf(outfp, "dbg2       segyfile:       %s\n", segyfile);
			fprintf(outfp, "dbg2       fileroot:       %s\n", fileroot);
			fprintf(outfp, "dbg2       decimatex:      %d\n", decimatex);
			fprintf(outfp, "dbg2       decimatey:      %d\n", decimatey);
			fprintf(outfp, "dbg2       plotmode:       %d\n", plotmode);
			fprintf(outfp, "dbg2       distancebin:    %f\n", distancebin);
			fprintf(outfp, "dbg2       startlon:       %f\n", startlon);
			fprintf(outfp, "dbg2       startlat:       %f\n", startlat);
			fprintf(outfp, "dbg2       endlon:         %f\n", endlon);
			fprintf(outfp, "dbg2       endlat:         %f\n", endlat);
			fprintf(outfp, "dbg2       tracemode:      %d\n", tracemode);
			fprintf(outfp, "dbg2       tracestart:     %d\n", tracestart);
			fprintf(outfp, "dbg2       traceend:       %d\n", traceend);
			fprintf(outfp, "dbg2       chanstart:      %d\n", chanstart);
			fprintf(outfp, "dbg2       chanend:        %d\n", chanend);
			fprintf(outfp, "dbg2       timesweep:      %f\n", timesweep);
			fprintf(outfp, "dbg2       timedelay:      %f\n", timedelay);
			// fprintf(outfp, "dbg2       ngridx:         %d\n", ngridx);
			// fprintf(outfp, "dbg2       ngridy:         %d\n", ngridy);
			// fprintf(outfp, "dbg2       ngridxy:        %d\n", ngridxy);
			fprintf(outfp, "dbg2       windowmode:     %d\n", windowmode);
			fprintf(outfp, "dbg2       windowstart:    %f\n", windowstart);
			fprintf(outfp, "dbg2       windowend:      %f\n", windowend);
			fprintf(outfp, "dbg2       agcmode:        %d\n", agcmode);
			fprintf(outfp, "dbg2       agcmaxvalue:    %f\n", agcmaxvalue);
			fprintf(outfp, "dbg2       agcwindow:      %f\n", agcwindow);
			fprintf(outfp, "dbg2       gainmode:       %d\n", gainmode);
			fprintf(outfp, "dbg2       gain:           %f\n", gain);
			fprintf(outfp, "dbg2       gainwindow:     %f\n", gainwindow);
			fprintf(outfp, "dbg2       gaindelay:      %f\n", gaindelay);
			fprintf(outfp, "dbg2       filtermode:     %d\n", filtermode);
			fprintf(outfp, "dbg2       filterwindow:   %f\n", filterwindow);
			fprintf(outfp, "dbg2       geometrymode:   %d\n", geometrymode);
			fprintf(outfp, "dbg2       scale2distance: %d\n", scale2distance);
			fprintf(outfp, "dbg2       shotscale:      %f\n", shotscale);
			fprintf(outfp, "dbg2       timescale:      %f\n", timescale);
		}

		if (help)
			Return(usage(API, GMT_USAGE));
	}

	int error = MB_ERROR_NO_ERROR;

	int sinftracemode = MBSEGYGRID_USESHOT;
	int sinftracestart = 0;
	int sinftraceend = 0;
	int sinfchanstart = 0;
	int sinfchanend = -1;

	double sinftimesweep = 0.0;
	double sinftimedelay = 0.0;
	double sinfstartlon = 0.0;
	double sinfstartlat = 0.0;
	double sinfendlon = 0.0;
	double sinfendlat = 0.0;

	/* get segy limits if required */
	if (traceend < 1 || traceend < tracestart || timesweep <= 0.0 || (plotmode == MBSEGYGRID_PLOTBYDISTANCE && startlon == 0.0)) {
		get_segy_limits(verbose, segyfile, &sinftracemode, &sinftracestart, &sinftraceend, &sinfchanstart, &sinfchanend,
		                &sinftimesweep, &sinftimedelay, &sinfstartlon, &sinfstartlat, &sinfendlon, &sinfendlat, &error);
		if (traceend < 1 || traceend < tracestart) {
			if (!tracemode_set)
		                tracemode = (useshot_t)(sinftracemode);
			tracestart = sinftracestart;
			traceend = sinftraceend;
		}
		if (chanend < 1 || chanend < chanstart) {
			chanstart = sinfchanstart;
			chanend = sinfchanend;
		}
		if (timesweep <= 0.0) {
			timesweep = sinftimesweep;
			timedelay = sinftimedelay;
		}
		if (sinfstartlon != sinfendlon && sinfstartlat != sinfendlat) {
			startlon = sinfstartlon;
			startlat = sinfstartlat;
			endlon = sinfendlon;
			endlat = sinfendlat;
		}
	}

	/* check specified parameters */
	if (traceend < 1 || traceend < tracestart) {
		/* the program exits with MBIO's error here, which can be 0 (it is when no segy file was
		   given): as a module this is the error it is */
		GMT_Report(API, GMT_MSG_ERROR, "Bad trace numbers: %d %d specified...\n", tracestart, traceend);
		Return(GMT_RUNTIME_ERROR);
	}
	if (timesweep <= 0.0) {
		GMT_Report(API, GMT_MSG_ERROR, "Bad time sweep: %f specified...\n", timesweep);
		Return(GMT_RUNTIME_ERROR);
	}
	if (tracemode == MBSEGYGRID_USESHOTONLY) {
		chanstart = 0;
		chanend = -1;
	}

	/* initialize reading the segy file */
	void *mbsegyioptr;
	struct mb_segyasciiheader_struct asciiheader;
	struct mb_segyfileheader_struct fileheader;
	if (mb_segy_read_init(verbose, segyfile, &mbsegyioptr, &asciiheader, &fileheader, &error) != MB_SUCCESS) {
		char *message;
		mb_error(verbose, error, &message);
		GMT_Report(API, GMT_MSG_ERROR, "MBIO Error returned from function <mb_segy_read_init>: %s\n", message);
		GMT_Report(API, GMT_MSG_ERROR, "SEGY File <%s> not initialized for reading\n", segyfile);
		Return(GMT_RUNTIME_ERROR);
	}

	/* calculate implied grid parameters */
	char gridfile[MB_PATH_MAXLINE] = "";
	strcpy(gridfile, fileroot);
	strcat(gridfile, ".grd");
	const int ntraces =
		chanend >= chanstart
		? (traceend - tracestart + 1) * (chanend - chanstart + 1)
		: traceend - tracestart + 1;

	int ngridx = 0;
	int ngridy = 0;
	int ngridxy = 0;
	double sampleinterval = 0.0;
	double xmin;
	double xmax;
	double ymin;
	double ymax;
	double dx;
	double dy;
	double mtodeglon;
	double mtodeglat;
	double line_dx = 0.0;
	double line_dy = 0.0;

	/* set up plotting trace by trace */
	if (plotmode == MBSEGYGRID_PLOTBYTRACENUMBER) {
		ngridx = ntraces / decimatex;
		sampleinterval = 0.000001 * (double)(fileheader.sample_interval);
		ngridy = timesweep / sampleinterval / decimatey + 1;
		ngridxy = ngridx * ngridy;
		xmin = (double)tracestart - 0.5;
		xmax = (double)traceend + 0.5;
		ymax = -(timedelay - 0.5 * sampleinterval / decimatey);
		ymin = ymax - ngridy * sampleinterval * decimatey;
		/*ymax = timedelay + timesweep + 0.5 * sampleinterval / decimatey;*/
	}

	/* set up plotting trace by distance along a line */
	else if (plotmode == MBSEGYGRID_PLOTBYDISTANCE) {
		/* get distance scaling */
		mb_coor_scale(verbose, 0.5 * (startlat + endlat), &mtodeglon, &mtodeglat);
		dx = (endlon - startlon) / mtodeglon;
		dy = (endlat - startlat) / mtodeglat;
		const double line_distance = sqrt(dx * dx + dy * dy);
		line_dx = dx / line_distance;
		line_dy = dy / line_distance;

		ngridx = (int)(line_distance / distancebin / decimatex);
		sampleinterval = 0.000001 * (double)(fileheader.sample_interval);
		ngridy = timesweep / sampleinterval / decimatey + 1;
		ngridxy = ngridx * ngridy;
		xmin = -0.5 * distancebin;
		xmax = line_distance + 0.5 * distancebin;
		ymax = -(timedelay - 0.5 * sampleinterval / decimatey);
		ymin = ymax - ngridy * sampleinterval * decimatey;
		/*ymax = timedelay + timesweep + 0.5 * sampleinterval / decimatey;*/
	}

	/* get start and end samples */
	int iystart;
	int iyend;
	if (windowmode == MBSEGYGRID_WINDOW_OFF) {
		iystart = 0;
		iyend = ngridy - 1;
	}
	else if (windowmode == MBSEGYGRID_WINDOW_ON) {
		iystart = MAX((windowstart) / sampleinterval, 0.0);
		iyend = MIN((windowend) / sampleinterval, ngridy - 1.0);
	}
	// TODO(schwehr): What about MBSEGYGRID_WINDOW_SEAFLOOR?
	// TODO(schwehr): What about MBSEGYGRID_WINDOW_DEPTH?

	float *grid = NULL;
	status &= mb_mallocd(verbose, __FILE__, __LINE__, ngridxy * sizeof(float), (void **)&grid, &error);
	float *gridweight = NULL;
	status &= mb_mallocd(verbose, __FILE__, __LINE__, ngridxy * sizeof(float), (void **)&gridweight, &error);

	// TODO(schwehr): When is verbose ever negative?
	if (verbose >= 0) {
		fprintf(outfp, "\nMBsegygrid Parameters:\n");
		fprintf(outfp, "Input segy file:         %s\n", segyfile);
		fprintf(outfp, "Output fileroot:         %s\n", fileroot);
		fprintf(outfp, "Input Parameters:\n");
		fprintf(outfp, "     plot mode:          %d\n", plotmode);
		fprintf(outfp, "     trace mode:         %d\n", tracemode);
		fprintf(outfp, "     trace start:        %d\n", tracestart);
		fprintf(outfp, "     trace end:          %d\n", traceend);
		fprintf(outfp, "     channel start:      %d\n", chanstart);
		fprintf(outfp, "     channel end:        %d\n", chanend);
		fprintf(outfp, "     start longitude:    %f\n", startlon);
		fprintf(outfp, "     start latitude:     %f\n", startlat);
		fprintf(outfp, "     end longitude:      %f\n", endlon);
		fprintf(outfp, "     end latitude:       %f\n", endlat);
		fprintf(outfp, "     trace decimation:   %d\n", decimatex);
		fprintf(outfp, "     time sweep:         %f seconds\n", timesweep);
		fprintf(outfp, "     time delay:         %f seconds\n", timedelay);
		fprintf(outfp, "     sample interval:    %f seconds\n", sampleinterval);
		fprintf(outfp, "     sample decimation:  %d\n", decimatey);
		fprintf(outfp, "     window mode:        %d\n", windowmode);
		fprintf(outfp, "     window start:       %f seconds\n", windowstart);
		fprintf(outfp, "     window end:         %f seconds\n", windowend);
		fprintf(outfp, "     agcmode:            %d\n", agcmode);
		fprintf(outfp, "     gain mode:          %d\n", gainmode);
		fprintf(outfp, "     gain:               %f\n", gain);
		fprintf(outfp, "     gainwindow:         %f\n", gainwindow);
		fprintf(outfp, "     gaindelay:          %f\n", gaindelay);
		fprintf(outfp, "Output Parameters:\n");
		fprintf(outfp, "     grid filename:      %s\n", gridfile);
		fprintf(outfp, "     x grid dimension:   %d\n", ngridx);
		fprintf(outfp, "     y grid dimension:   %d\n", ngridy);
		fprintf(outfp, "     grid xmin:          %f\n", xmin);
		fprintf(outfp, "     grid xmax:          %f\n", xmax);
		fprintf(outfp, "     grid ymin:          %f\n", ymin);
		fprintf(outfp, "     grid ymax:          %f\n", ymax);
		fprintf(outfp, "     NaN values used to flag regions with no data\n");
		if (scale2distance) {
			fprintf(outfp, "     shot and time scaled to distance in meters\n");
			fprintf(outfp, "     shotscale:          %f\n", shotscale);
			fprintf(outfp, "     timescale:          %f\n", timescale);
			fprintf(outfp, "     scaled grid xmin    %f\n", 0.0);
			fprintf(outfp, "     scaled grid xmax:   %f\n", shotscale * (xmax - xmin));
			fprintf(outfp, "     scaled grid ymin:   %f\n", 0.0);
			fprintf(outfp, "     scaled grid ymax:   %f\n", timescale * (ymax - ymin));
		}
	}
	if (verbose > 0)
		fprintf(outfp, "\n");

	float *worktrace = NULL;
	float *filtertrace = NULL;
	double gridmintot = 0.0;
	double gridmaxtot = 0.0;

	if (status == MB_SUCCESS) {
		/* initialize grid and weight arrays */
		for (int k = 0; k < ngridxy; k++) {
			grid[k] = 0.0;
			gridweight[k] = 0.0;
		}

		bool traceok;
		int filtertrace_alloc = 0;
		int worktrace_alloc = 0;
		int ix;
		int iy;
		int tracecount;
		int tracenum;
		int channum;
		double btimesave;
		double dtimesave;

		/* read and print data */
		int nread = 0;
		while (error <= MB_ERROR_NO_ERROR) {
			struct mb_segytraceheader_struct traceheader;
			float *trace = NULL;

			error = MB_ERROR_NO_ERROR;

			/* read a trace */
			status = mb_segy_read_trace(verbose, mbsegyioptr, &traceheader, &trace, &error);

			/* now process the trace */
			if (status == MB_SUCCESS) {
				/* figure out where this trace is in the grid laterally */
				double trace_x = 0.0;
				if (plotmode == MBSEGYGRID_PLOTBYTRACENUMBER) {
					if (tracemode == MBSEGYGRID_USESHOT) {
						tracenum = traceheader.shot_num;
						channum = traceheader.shot_tr;
					}
					else if (tracemode == MBSEGYGRID_USECMP) {
						tracenum = traceheader.rp_num;
						channum = traceheader.rp_tr;
					}
					else if (tracemode == MBSEGYGRID_USESHOTONLY) {
						tracenum = traceheader.shot_num;
						channum = 0;
					}
					if (tracemode != MBSEGYGRID_USESHOTONLY && chanend >= chanstart) {
						tracecount = (tracenum - tracestart) * (chanend - chanstart + 1) + (channum - chanstart);
					}
					else {
						tracecount = tracenum - tracestart;
					}
					ix = tracecount / decimatex;

					/* now check if this is a trace of interest */
					traceok = true;
					if (tracenum < tracestart || tracenum > traceend)
						traceok = false;
					else if (chanend >= chanstart && (channum < chanstart || channum > chanend))
						traceok = false;
					else if (tracecount % decimatex != 0)
						traceok = false;
				}
				else if (plotmode == MBSEGYGRID_PLOTBYDISTANCE) {
					const double factor =
						traceheader.coord_scalar < 0
						? 1.0 / ((float)(-traceheader.coord_scalar)) / 3600.0
						: (float)traceheader.coord_scalar / 3600.0;
					// TODO(schwehr): Why cast to float when doing to a double?
					double navlon =
						traceheader.src_long != 0
						? factor * ((float)traceheader.src_long)
						: factor * ((float)traceheader.grp_long);
					double navlat =
						traceheader.src_lat != 0
						? factor * ((float)traceheader.src_lat)
						: factor * ((float)traceheader.grp_lat);
					if (lonflip < 0) {
						if (navlon > 0.)
							navlon = navlon - 360.;
						else if (navlon < -360.)
							navlon = navlon + 360.;
					}
					else if (lonflip == 0) {
						if (navlon > 180.)
							navlon = navlon - 360.;
						else if (navlon < -180.)
							navlon = navlon + 360.;
					}
					else {
						if (navlon > 360.)
							navlon = navlon - 360.;
						else if (navlon < 0.)
							navlon = navlon + 360.;
					}
					dx = (navlon - startlon) / mtodeglon;
					dy = (navlat - startlat) / mtodeglat;
					trace_x = dx * line_dx + dy * line_dy;
					ix = ((int)((trace_x - 0.5 * distancebin) / distancebin)) / decimatex;
					if (ix >= 0 && ix < ngridx)
						traceok = true;
					else
						traceok = false;
				}

				/* figure out where this trace is in the grid vertically */
				double factor =
					traceheader.elev_scalar < 0
					? 1.0 / ((float)(-traceheader.elev_scalar))
					: (float)traceheader.elev_scalar;
				double btime;
				double dtime;
				if (traceheader.src_depth > 0) {
					btime = factor * traceheader.src_depth / 750.0 + 0.001 * traceheader.delay_mils;
					dtime = factor * traceheader.src_depth / 750.0;
					btimesave = btime;
					dtimesave = dtime;
				}
				else if (traceheader.src_elev > 0) {
					btime = -factor * traceheader.src_elev / 750.0 + 0.001 * traceheader.delay_mils;
					dtime = -factor * traceheader.src_elev / 750.0;
					btimesave = btime;
					dtimesave = dtime;
				}
				else {
					btime = btimesave;
					dtime = dtimesave;
				}
				double stimesave = 0.0;
				double stime;
				if (traceheader.src_wbd > 0) {
					stime = factor * traceheader.src_wbd / 750.0;
					stimesave = stime;
				}
				else {
					stime = stimesave;
				}
				const int iys = (btime - timedelay) / sampleinterval;

				/* get trace min and max */
				double tracemin = trace[0];
				double tracemax = trace[0];
				for (int i = 0; i < traceheader.nsamps; i++) {
					tracemin = MIN(tracemin, (double)(trace[i]));
					tracemax = MAX(tracemin, (double)(trace[i]));
				}

				if ((verbose == 0 && nread % 250 == 0) || (nread % 25 == 0)) {
					if (traceok)
						fprintf(outfp, "PROCESS ");
					else
						fprintf(outfp, "IGNORE  ");
					if (tracemode == MBSEGYGRID_USESHOT)
						fprintf(outfp, "read:%d position:%d shot:%d channel:%d ", nread, tracecount, tracenum, channum);
					else
						fprintf(outfp, "read:%d position:%d rp:%d channel:%d ", nread, tracecount, tracenum, channum);
					if (plotmode == MBSEGYGRID_PLOTBYDISTANCE)
						fprintf(outfp, "distance:%.3f ", trace_x);
					fprintf(outfp, "%4.4d/%3.3d %2.2d:%2.2d:%2.2d.%3.3d samples:%d interval:%d usec minmax: %f %f\n",
					        traceheader.year, traceheader.day_of_yr, traceheader.hour, traceheader.min, traceheader.sec,
					        traceheader.mils, traceheader.nsamps, traceheader.si_micros, tracemin, tracemax);
				}

				/* now actually process traces of interest */
				if (traceok) {
					/* get bounds of trace in depth window mode */
					if (windowmode == MBSEGYGRID_WINDOW_DEPTH) {
						iystart = (int)((dtime + windowstart - timedelay) / sampleinterval);
						iystart = MAX(iystart, 0);
						iyend = (int)((dtime + windowend - timedelay) / sampleinterval);
						iyend = MIN(iyend, ngridy - 1);
					}
					else if (windowmode == MBSEGYGRID_WINDOW_SEAFLOOR) {
						iystart = MAX((stime + windowstart - timedelay) / sampleinterval, 0.0);
						iyend = MIN((stime + windowend - timedelay) / sampleinterval, ngridy - 1.0);
					}

					/* apply gain if desired */
					if (gainmode == MBSEGYGRID_GAIN_TZERO || gainmode == MBSEGYGRID_GAIN_SEAFLOOR) {
						int igainstart =
							gainmode == MBSEGYGRID_GAIN_TZERO
							? (dtime - btime + gaindelay) / sampleinterval
							: (stime - btime + gaindelay) / sampleinterval;
						igainstart = MAX(0, igainstart);
						int igainend;
						if (gainwindow <= 0.0) {
							igainend = traceheader.nsamps - 1;
						} else {
							igainend = igainstart + gainwindow / sampleinterval;
							igainend = MIN(traceheader.nsamps - 1, igainend);
						}
						for (int i = 0; i <= igainstart; i++) {
							trace[i] = 0.0;
						}
						for (int i = igainstart; i <= igainend; i++) {
							const double gtime = (i - igainstart) * sampleinterval;
							factor = 1.0 + gain * gtime;
							trace[i] = trace[i] * factor;
						}
						for (int i = igainend + 1; i <= traceheader.nsamps; i++) {
							trace[i] = 0.0;
						}
					}
					else if (gainmode == MBSEGYGRID_GAIN_AGCSEAFLOOR) {
						int igainstart = (stime - btime - 0.5 * gainwindow) / sampleinterval;
						igainstart = MAX(0, igainstart);
						int igainend = (stime - btime + 0.5 * gainwindow) / sampleinterval;
						igainend = MIN(traceheader.nsamps - 1, igainend);
						double tmax = fabs(trace[igainstart]);
						for (int i = igainstart; i <= igainend; i++) {
							tmax = MAX(tmax, (double)(fabs(trace[i])));
						}
						if (tmax > 0.0)
							factor = gain / tmax;
						else
							factor = 1.0;
						for (int i = 0; i <= traceheader.nsamps; i++) {
							trace[i] *= factor;
						}
					}

					/* apply filtering if desired */
					if (filtermode != MBSEGYGRID_FILTER_OFF) {
						if (worktrace == NULL || traceheader.nsamps > worktrace_alloc) {
							status = mb_reallocd(verbose, __FILE__, __LINE__, traceheader.nsamps * sizeof(float),
							                     (void **)&worktrace, &error);
							worktrace_alloc = traceheader.nsamps;
						}
						const int nfilter = 2 * ((int)(0.5 * filterwindow / sampleinterval)) + 1;
						if (filtertrace == NULL || nfilter > filtertrace_alloc) {
							status =
							    mb_reallocd(verbose, __FILE__, __LINE__, nfilter * sizeof(float), (void **)&filtertrace, &error);
							filtertrace_alloc = nfilter;
						}
						// double filtersum = 0.0;
						for (int j = 0; j < nfilter; j++) {
							const double cos_arg = (0.5 * M_PI * (j - nfilter / 2)) / (0.5 * nfilter);
							filtertrace[j] = cos(cos_arg);
							// filtersum += filtertrace[j];
						}
						for (int i = 0; i <= traceheader.nsamps; i++) {
							worktrace[i] = 0.0;
							double filtersum = 0.0;
							const int jstart = MAX(nfilter / 2 - i, 0);
							const int jend = MIN(nfilter - 1, nfilter - 1 + (traceheader.nsamps - 1 - nfilter / 2 - i));
							for (int j = jstart; j <= jend; j++) {
								const int ii = i - nfilter / 2 + j;
								worktrace[i] += filtertrace[j] * trace[ii];
								filtersum += filtertrace[j];
							}
							worktrace[i] /= filtersum;
						}
						for (int i = 0; i <= traceheader.nsamps; i++) {
							trace[i] = worktrace[i];
						}
					}

					/* apply agc if desired */
					if (agcmode && agcwindow > 0.0) {
						if (worktrace == NULL || traceheader.nsamps > worktrace_alloc) {
							status = mb_reallocd(verbose, __FILE__, __LINE__, traceheader.nsamps * sizeof(float),
							                     (void **)&worktrace, &error);
							worktrace_alloc = traceheader.nsamps;
						}
						const int iagchalfwindow = 0.5 * agcwindow / sampleinterval;
						for (int i = 0; i <= traceheader.nsamps; i++) {
							int igainstart = i - iagchalfwindow;
							igainstart = MAX(0, igainstart);
							int igainend = i + iagchalfwindow;
							igainend = MIN(traceheader.nsamps - 1, igainend);
							double tmax = 0.0;
							for (int j = igainstart; j <= igainend; j++) {
								tmax = MAX(tmax, (double)(fabs(trace[j])));
							}
							if (tmax > 0.0)
								worktrace[i] = trace[i] * agcmaxvalue / tmax;
							else
								worktrace[i] = trace[i];
						}
						for (int i = 0; i <= traceheader.nsamps; i++) {
							trace[i] = worktrace[i];
						}
					}
					else if (agcmode) {
						double tmax = 0.0;
						for (int i = 0; i <= traceheader.nsamps; i++) {
							tmax = MAX(tmax, (double)(fabs(trace[i])));
						}
						if (tmax > 0.0)
							factor = agcmaxvalue / tmax;
						else
							factor = 1.0;
						for (int i = 0; i <= traceheader.nsamps; i++) {
							trace[i] *= factor;
						}
					}

					/* process trace for simple vertical geometry */
					if (geometrymode == MBSEGYGRID_GEOMETRY_VERTICAL) {
						for (int i = 0; i < traceheader.nsamps; i++) {
							iy = (ngridy - 1) - (iys + i / decimatey);
							const int k = ix * ngridy + iy;
							if (iy >= iystart && iy <= iyend) {
								grid[k] += trace[i];
								gridweight[k] += 1.0;
							}
						}
					}

					/* process trace for real geometry using pitch */
					else /* if (geometrymode == MBSEGYGRID_GEOMETRY_REAL) */
					{
						const double cosfactor = cos(DTR * traceheader.pitch);
						for (int i = 0; i < traceheader.nsamps; i++) {
							/* get corrected y location of this sample
							  in the section grid using the pitch angle */
							const int iyc = iys + (int)(cosfactor * ((double)i)) / decimatey;

							/* get the index of the sample location */
							if (iyc >= iystart && iyc <= iyend) {
								iy = (ngridy - 1) - iyc;
								const int k = ix * ngridy + iy;
								grid[k] += trace[i];
								gridweight[k] += 1.0;
							}
						}
					}
				}
			}

			/* now process the trace */
			if (status == MB_SUCCESS)
				nread++;
		}

		/* calculate the grid */
		gridmintot = 0.0;
		gridmaxtot = 0.0;
		for (int k = 0; k < ngridxy; k++) {
			if (gridweight[k] > 0.0) {
				grid[k] = grid[k] / gridweight[k];
				gridmintot = MIN((double)(grid[k]), gridmintot);
				gridmaxtot = MAX((double)(grid[k]), gridmaxtot);
			}
			else {
				grid[k] = NAN;
			}
		}
	}

	/* grid controls */
	char xlabel[MB_PATH_MAXLINE] = "";
	char ylabel[MB_PATH_MAXLINE] = "";

	int plot_status;

	/* write out the grid */
	error = MB_ERROR_NO_ERROR;
	status = MB_SUCCESS;
	char projection[MB_PATH_MAXLINE] = "";
	strcpy(projection, "SeismicProfile");
	if (scale2distance) {
		strcpy(xlabel, "Distance (m)");
		strcpy(ylabel, "Depth (m)");
		xmax = shotscale * (xmax - xmin);
		xmin = 0.0;
		ymin = timescale * ymin;
		ymax = timescale * ymax;
		dx = shotscale * decimatex;
		dy = timescale * sampleinterval / decimatey;
	} else {
		strcpy(xlabel, "Trace Number");
		strcpy(ylabel, "Travel Time (seconds)");
		dx = (double)decimatex;
		dy = sampleinterval / decimatey;
	}

	char zlabel[MB_PATH_MAXLINE] = "";
	strcpy(zlabel, "Trace Signal");
	char title[MB_PATH_MAXLINE+100] = "";
	snprintf(title, sizeof(title), "Seismic Grid from %s", segyfile);
        const double NaN = NAN;
	char **hist_argv = NULL;
	const int hist_argc = mb_gmt_history_args(API, options, program_name, &hist_argv);
	status &= mb_write_gmt_grd(verbose, gridfile, grid, NaN, ngridx, ngridy, xmin, xmax, ymin, ymax, gridmintot, gridmaxtot, dx,
	                          dy, xlabel, ylabel, zlabel, title, projection, hist_argc, hist_argv, &error);
	mb_gmt_history_free(API, hist_argc, hist_argv);

	status &= mb_segy_close(verbose, &mbsegyioptr, &error);

	/* deallocate memory for grid array */
	if (worktrace != NULL)
		status = mb_freed(verbose, __FILE__, __LINE__, (void **)&worktrace, &error);
	if (filtertrace != NULL)
		status = mb_freed(verbose, __FILE__, __LINE__, (void **)&filtertrace, &error);
	status &= mb_freed(verbose, __FILE__, __LINE__, (void **)&grid, &error);
	status &= mb_freed(verbose, __FILE__, __LINE__, (void **)&gridweight, &error);

	/* run mbm_grdplot */
	const double xwidth = MIN(0.01 * (double)ngridx, 55.0);
	const double ywidth = MIN(0.01 * (double)ngridy, 28.0);
	char plot_cmd[5*MB_PATH_MAXLINE] = "";
	char qgrid[2 * MB_PATH_MAXLINE + 2];
	snprintf(plot_cmd, sizeof(plot_cmd), "mbm_grdplot -I%s -JX%f/%f -G1 -V -L\"File %s - %s:%s\"",
	         shell_word(gridfile, qgrid, sizeof(qgrid)), xwidth, ywidth, gridfile, title,
	        zlabel);
	if (verbose) {
		fprintf(outfp, "\nexecuting mbm_grdplot...\n%s\n", plot_cmd);
	}
	plot_status = system(plot_cmd);
	// TODO(schwehr): man of mbm_grdplot does not describe the return code.  Only 0 is success.
	if (plot_status != 0) {
		fprintf(outfp, "\nError executing mbm_grdplot on grid file %s\n", gridfile);
	}

	if (verbose >= 4)
		status &= mb_memory_list(verbose, &error);

	if (verbose >= 2) {
		fprintf(outfp, "\ndbg2  Program <%s> completed\n", program_name);
		fprintf(outfp, "dbg2  Ending status:\n");
		fprintf(outfp, "dbg2       status:  %d\n", status);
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
