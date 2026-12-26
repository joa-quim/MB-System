/*--------------------------------------------------------------------
 *    The MB-system:  mbinfo.c   (GMT-module rewrite of mbinfo.cc)
 *
 *    Original mbinfo.c (1993) by D. W. Caress.
 *    Re-converted from current upstream src/utilities/mbinfo.cc back
 *    to C and wrapped as a GMT module entry so it can be invoked from
 *    the GMT API (and therefore from Julia FFI / Matlab MEX via GMT).
 *
 *    Copyright (c) 1993-2026 by
 *    David W. Caress (caress@mbari.org)  — MBARI
 *    Dale N. Chayes  — University of New Hampshire CCOM
 *    Christian dos Santos Ferreira  — MARUM
 *
 *    See README.md for copying and redistribution conditions.
 *--------------------------------------------------------------------*/
/*
 * MBINFO reads a swath sonar data file and outputs basic statistics.
 * Full parity with mbinfo.cc: variance computation (-P), JSON/XML output
 * (-X), coverage mask (-M), debug record options, metadata parsing.
 */

#define THIS_MODULE_NAME    "mbinfo"
#define THIS_MODULE_LIB		"mbsystem"
#define THIS_MODULE_PURPOSE "Read swath sonar data file and output statistics"
/* Primary input is the swath file or datalist given with -I; its product is the statistics table on stdout. */
#define THIS_MODULE_KEYS    "ID{,>D}"
#define THIS_MODULE_NEEDS		""
#define THIS_MODULE_OPTIONS		"->V"

#include "gmt_dev.h"
#include "mb_gmt_compat.h"

#include "mb_define.h"
#include "mb_io.h"
#include "mb_status.h"
#include "mb_gmt_text.h"

#define MBINFO_MAXPINGS 50
#define MBINFO_BS_STATES_MAX 8

typedef enum {
	FREE_TEXT = 0,
	JSON = 1,
	XML = 2,
	MAX_OUTPUT_FORMAT = 2
} output_format_t;

struct mbi_ping {
	char   *beamflag;
	double *bath;
	double *bathlon;
	double *bathlat;
	double *amp;
	double *ss;
	double *sslon;
	double *sslat;
};

/* --- Control structure ----------------------------------------------- */

struct MBINFO_CTRL {
	struct mbi_A { bool active; } A;   /* backscatter levels */
	struct mbi_B { bool active; int t[7]; } B;
	struct mbi_C { bool active; } C;   /* comments */
	struct mbi_D { bool active; } D;   /* debug record types */
	struct mbi_E { bool active; int t[7]; } E;
	struct mbi_H { bool active; } H;   /* help */
	struct mbi_K { int n; mb_name id[MB_NUM_DEBUG_RECORD_MAX]; } K;   /* debug record contents */
	struct mbi_F { bool active; int format; } F;
	struct mbi_G { bool active; } G;   /* good-nav-only */
	struct mbi_I { bool active; char *inputfile; } I;
	struct mbi_L { bool active; int lonflip; } L;
	struct mbi_M { bool active; int nx, ny; double bounds[4]; bool bounds_set; } M;
	struct mbi_N { bool active; } N;   /* print notices */
	struct mbi_O { bool active; } O;   /* output to file */
	struct mbi_P { bool active; int pings; } P;
	struct mbi_Q { bool active; } Q;   /* quick */
	struct mbi_R { bool active; double bounds[4]; } R;
	struct mbi_S { bool active; double speedmin; } S;
	struct mbi_T { bool active; double timegap; } T;
	struct mbi_W { bool active; } W;   /* use feet */
	struct mbi_X { bool active; output_format_t output_format; } X;
};

static void *New_mbinfo_Ctrl(struct GMT_CTRL *GMT) {
	struct MBINFO_CTRL *Ctrl = gmt_M_memory(GMT, NULL, 1, struct MBINFO_CTRL);
	Ctrl->X.output_format = FREE_TEXT;
	return Ctrl;
}

static void Free_mbinfo_Ctrl(struct GMT_CTRL *GMT, struct MBINFO_CTRL *Ctrl) {
	if (!Ctrl) return;
	if (Ctrl->I.inputfile) free(Ctrl->I.inputfile);
	gmt_M_free(GMT, Ctrl);
}

/* Translation table from the program's long options to the module's short ones. The two debug
   options and --backscatter are long-only in the program; -D, -K and -A are the short letters
   they get here. */
static struct GMT_KEYWORD_DICTIONARY module_kw[] = {
	/* separator, short_option, long_option, short_directives, long_directives, short_modifiers, long_modifiers, transproc_mask */
	{ 0, 'B', "begin-time",            "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'A', "backscatter",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'R', "bounds",                "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'C', "comments",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'D', "debug-record-types",    "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'K', "debug-record-contents", "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'E', "end-time",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'F', "format",                "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'G', "good-nav",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'H', "help",                  "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'I', "input",                 "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'L', "longitude-domain",      "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'M', "mask-dimensions",       "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'N', "notices",               "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'O', "output-file",           "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'X', "output-format",         "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'P', "ping-variances",        "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'Q', "quick",                 "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'S', "speed-minimum",         "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'T', "time-gap",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'W', "use-feet",              "", "", "", "", GMT_TP_STANDARD },
	{ 0, 'v', "verbose",               "", "", "", "", GMT_TP_STANDARD },
	{ 0, '\0', "", "", "", "", "", 0 }  /* End of list marked with empty option and strings */
};

static int usage(struct GMTAPI_CTRL *API, int level) {
	gmt_show_name_and_purpose(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_PURPOSE);
	if (level == GMT_MODULE_PURPOSE) return GMT_NOERROR;
	GMT_Usage(API, 0, "usage: %s -I<file> [-A] [-B<yr/mo/da/hr/mn/sc>] [-C] [-D] [-E<yr/mo/da/hr/mn/sc>] [-F<format>] [-G] [-H] "
	          "[-K<record_id>] [-L<lonflip>] [-M<nx>/<ny>[/<w>/<e>/<s>/<n>]] [-N] [-O] [-P<pings>] [-Q] [-R<w>/<e>/<s>/<n>] "
	          "[-S<speed>] [-T<timegap>] [-W] [-X<fmt>] [%s]\n", THIS_MODULE_NAME, GMT_V_OPT);
	if (level == GMT_SYNOPSIS) return GMT_MODULE_SYNOPSIS;
	GMT_Message(API, GMT_TIME_NONE, "  REQUIRED ARGUMENTS:\n");
	GMT_Usage(API, 1, "\n-I<file> (--input=)");
	GMT_Usage(API, -2, "Swath data file or datalist.");
	GMT_Message(API, GMT_TIME_NONE, "\n  OPTIONAL ARGUMENTS:\n");
	GMT_Usage(API, 1, "\n-A (--backscatter)");
	GMT_Usage(API, -2, "Report the backscatter level states and acquisition parameters.");
	GMT_Usage(API, 1, "\n-B<yr/mo/da/hr/mn/sc> (--begin-time=)");
	GMT_Usage(API, -2, "Begin time.");
	GMT_Usage(API, 1, "\n-C (--comments)");
	GMT_Usage(API, -2, "List the comment records.");
	GMT_Usage(API, 1, "\n-D (--debug-record-types)");
	GMT_Usage(API, -2, "List the record types read.");
	GMT_Usage(API, 1, "\n-E<yr/mo/da/hr/mn/sc> (--end-time=)");
	GMT_Usage(API, -2, "End time.");
	GMT_Usage(API, 1, "\n-F<format> (--format=)");
	GMT_Usage(API, -2, "MBIO format id [inferred from the file name].");
	GMT_Usage(API, 1, "\n-G (--good-nav)");
	GMT_Usage(API, -2, "Use only good navigation.");
	GMT_Usage(API, 1, "\n-H (--help)");
	GMT_Usage(API, -2, "Print this help.");
	GMT_Usage(API, 1, "\n-K<record_id> (--debug-record-contents=)");
	GMT_Usage(API, -2, "Dump the contents of this record type (repeatable).");
	GMT_Usage(API, 1, "\n-L<lonflip> (--longitude-domain=)");
	GMT_Usage(API, -2, "Longitude range: -1 = [-360,0], 0 = [-180,180], 1 = [0,360].");
	GMT_Usage(API, 1, "\n-M<nx>/<ny>[/<w>/<e>/<s>/<n>] (--mask-dimensions=)");
	GMT_Usage(API, -2, "Coverage mask dimensions [and bounds].");
	GMT_Usage(API, 1, "\n-N (--notices)");
	GMT_Usage(API, -2, "List the data notices.");
	GMT_Usage(API, 1, "\n-O (--output-file)");
	GMT_Usage(API, -2, "Write <file>.inf (or _inf.json, _inf.xml) instead of the standard output.");
	GMT_Usage(API, 1, "\n-P<pings> (--ping-variances=)");
	GMT_Usage(API, -2, "Pings averaged for the beam variances.");
	GMT_Usage(API, 1, "\n-Q (--quick)");
	GMT_Usage(API, -2, "Quick: read the existing .inf files of a datalist.");
	GMT_Usage(API, 1, "\n-R<w>/<e>/<s>/<n> (--bounds=)");
	GMT_Usage(API, -2, "Bounds.");
	GMT_Usage(API, 1, "\n-S<speed> (--speed-minimum=)");
	GMT_Usage(API, -2, "Minimum speed.");
	GMT_Usage(API, 1, "\n-T<timegap> (--time-gap=)");
	GMT_Usage(API, -2, "Time gap.");
	GMT_Usage(API, 1, "\n-W (--use-feet)");
	GMT_Usage(API, -2, "Bathymetry in feet.");
	GMT_Usage(API, 1, "\n-X<fmt> (--output-format=)");
	GMT_Usage(API, -2, "0 free text [Default], 1 JSON, 2 XML.");
	GMT_Option(API, "V,.");
	return GMT_MODULE_USAGE;
}

static int parse(struct GMT_CTRL *GMT, struct MBINFO_CTRL *Ctrl, struct GMT_OPTION *options) {
	unsigned int n_errors = 0, n_files = 0;
	int n;
	struct GMT_OPTION *opt;
	struct GMTAPI_CTRL *API = GMT->parent;

	for (opt = options; opt; opt = opt->next) {
		switch (opt->option) {
		case '<':
			Ctrl->I.active = true;
			if (gmt_check_filearg(GMT, '<', opt->arg, GMT_IN, GMT_IS_DATASET)) {
				Ctrl->I.inputfile = strdup(opt->arg);
				n_files = 1;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax -< option\n"); n_errors++; }
			break;
		/* Every option keeps the program's lower-case alias: GMT_Parse_Common only touches the
		   common options named in THIS_MODULE_OPTIONS (-V), so these arrive here untouched. */
		case 'A': Ctrl->A.active = true; break;
		case 'B': case 'b':
			Ctrl->B.t[6] = 0;
			n = sscanf(opt->arg, "%d/%d/%d/%d/%d/%d",
			           &Ctrl->B.t[0], &Ctrl->B.t[1], &Ctrl->B.t[2],
			           &Ctrl->B.t[3], &Ctrl->B.t[4], &Ctrl->B.t[5]);
			if (n == 6) Ctrl->B.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'C': case 'c': Ctrl->C.active = true; break;
		case 'D': Ctrl->D.active = true; break;
		case 'K':
			if (Ctrl->K.n < MB_NUM_DEBUG_RECORD_MAX) {
				strncpy(Ctrl->K.id[Ctrl->K.n], opt->arg, sizeof (mb_name) - 1);
				Ctrl->K.n++;
			}
			break;
		case 'E': case 'e':
			Ctrl->E.t[6] = 0;
			n = sscanf(opt->arg, "%d/%d/%d/%d/%d/%d",
			           &Ctrl->E.t[0], &Ctrl->E.t[1], &Ctrl->E.t[2],
			           &Ctrl->E.t[3], &Ctrl->E.t[4], &Ctrl->E.t[5]);
			if (n == 6) Ctrl->E.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'F': case 'f':
			n = sscanf(opt->arg, "%d", &Ctrl->F.format);
			if (n > 0) Ctrl->F.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'G': case 'g': Ctrl->G.active = true; break;
		case 'H': case 'h': Ctrl->H.active = true; break;
		case 'I': case 'i':
			if (!gmt_access(GMT, opt->arg, R_OK)) {
				Ctrl->I.inputfile = strdup(opt->arg);
				Ctrl->I.active = true;
				n_files = 1;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax -I option (file not found)\n"); n_errors++; }
			break;
		case 'L': case 'l':
			n = sscanf(opt->arg, "%d", &Ctrl->L.lonflip);
			if (n > 0) Ctrl->L.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'M': case 'm': {
			n = sscanf(opt->arg, "%d/%d/%lf/%lf/%lf/%lf",
			           &Ctrl->M.nx, &Ctrl->M.ny,
			           &Ctrl->M.bounds[0], &Ctrl->M.bounds[1],
			           &Ctrl->M.bounds[2], &Ctrl->M.bounds[3]);
			if (n >= 2 && Ctrl->M.nx > 0 && Ctrl->M.ny > 0) Ctrl->M.active = true;
			if (n == 6 && Ctrl->M.bounds[1] > Ctrl->M.bounds[0] && Ctrl->M.bounds[3] > Ctrl->M.bounds[2])
				Ctrl->M.bounds_set = true;
			break;
		}
		case 'N': case 'n': Ctrl->N.active = true; break;
		case 'O': case 'o': Ctrl->O.active = true; break;
		case 'P': case 'p':
			n = sscanf(opt->arg, "%d", &Ctrl->P.pings);
			if (n > 0) Ctrl->P.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'Q': case 'q': Ctrl->Q.active = true; break;
		case 'R': case 'r':
			mb_get_bounds(opt->arg, Ctrl->R.bounds);
			Ctrl->R.active = true;
			break;
		case 'S': case 's':
			n = sscanf(opt->arg, "%lf", &Ctrl->S.speedmin);
			if (n > 0) Ctrl->S.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'T': case 't':
			n = sscanf(opt->arg, "%lf", &Ctrl->T.timegap);
			if (n > 0) Ctrl->T.active = true; else { GMT_Report(API, GMT_MSG_NORMAL, "Syntax error -%c option\n", opt->option); n_errors++; }
			break;
		case 'W': case 'w': Ctrl->W.active = true; break;
		case 'v':	/* the program's -v: verbosity, as -V */
			GMT->current.setting.verbose = GMT_MSG_INFORMATION;
			break;
		case 'X': case 'x': {
			int tmp;
			n = sscanf(opt->arg, "%d", &tmp);
			if (n > 0 && tmp >= 0 && tmp <= MAX_OUTPUT_FORMAT) {
				Ctrl->X.output_format = (output_format_t)tmp;
				Ctrl->X.active = true;
			} else { GMT_Report(API, GMT_MSG_NORMAL, "Invalid output format for -X\n"); n_errors++; }
			break;
		}
		default:
			n_errors += gmt_default_option_error(GMT, opt);
			break;
		}
	}

	if (Ctrl->H.active) return GMT_NOERROR;	/* help: no input needed */
	n_errors += gmt_M_check_condition(GMT, n_files != 1,
	                                  "Must specify one input file (-I)\n");
	return n_errors ? GMT_PARSE_ERROR : GMT_NOERROR;
}

#define bailout(code)  { gmt_M_free_options(mode); return (code); }
#define Return(code)   { if (output) mb_gmt_text_end(output); Free_mbinfo_Ctrl(GMT, Ctrl); gmt_end_module(GMT, GMT_cpy); bailout(code); }

EXTERN_MSC int GMT_mbinfo(void *V_API, int mode, void *args);

/* helper: emit JSON metadata (single-row pattern from mbinfo.cc) */
static void emit_meta_json(struct MB_GMT_TEXT *out, int *meta, const char *tag, const char *value) {
	if (*meta == 0) mb_gmt_text_put(out, "\"%s\":\"%s\",\n", tag, value);
	(*meta)++;
}

/* describe a backscatter level state (MB_RADIO_* bits) as text */
static void mbinfo_bs_state_string(int state, char *string, size_t size) {
	const struct {
		int bit;
		const char *name;
	} terms[] = {{MB_RADIO_SOURCE_LEVEL, "source level"},
							 {MB_RADIO_RX_SENSITIVITY, "receiver sensitivity"},
							 {MB_RADIO_RANGE_LOSS, "range loss"},
							 {MB_RADIO_AREA_FLAT, "flat-seafloor area"},
							 {MB_RADIO_ANGLE_MODEL, "angle model"},
							 {MB_RADIO_CALIBRATION, "calibration"},
							 {MB_RADIO_AREA_TRUE, "true-seafloor area"},
							 {MB_RADIO_UNKNOWN, "unknown"},
							 {MB_RADIO_BEAM_PATTERN, "beam pattern table"},
							 {MB_RADIO_GAIN_RANGE, "gain: range law and source level"}};
	string[0] = '\0';
	for (size_t i = 0; i < sizeof(terms) / sizeof(terms[0]); i++) {
		if (state & terms[i].bit) {
			const size_t len = strlen(string);
			snprintf(&string[len], size - len, "%s%s", len > 0 ? ", " : "", terms[i].name);
		}
	}
	if (string[0] == '\0')
		snprintf(string, size, "none");
}

int GMT_mbinfo(void *V_API, int mode, void *args) {
	int    error = MB_ERROR_NO_ERROR;

	struct MBINFO_CTRL *Ctrl = NULL;
	struct GMT_CTRL    *GMT = NULL, *GMT_cpy = NULL;
	struct GMT_OPTION  *options = NULL;
	struct MB_GMT_TEXT *output = NULL;	/* the listing: GMT records, or the program's own file (-O) */
	struct GMTAPI_CTRL *API = gmt_get_api_ptr(V_API);

	if (API == NULL) return GMT_NOT_A_SESSION;
	if (mode == GMT_MODULE_PURPOSE) return usage(API, GMT_MODULE_PURPOSE);
	options = GMT_Create_Options(API, mode, args);
	if (API->error) return API->error;
	if ((error = gmt_report_usage(API, options, 0, usage)) != GMT_NOERROR) bailout(error);

	if ((GMT = gmt_init_module(API, THIS_MODULE_LIB, THIS_MODULE_NAME, THIS_MODULE_KEYS, THIS_MODULE_NEEDS,
	                           module_kw, &options, &GMT_cpy)) == NULL) bailout(API->error);
	if (GMT_Parse_Common(API, THIS_MODULE_OPTIONS, options)) Return(API->error);

	Ctrl = New_mbinfo_Ctrl(GMT);
	if ((error = parse(GMT, Ctrl, options)) != 0) Return(error);
	if (Ctrl->H.active) Return(usage(API, GMT_USAGE));

	int verbose = GMT->common.V.active;
	int format, pings_get = 1, lonflip;
	double bounds[4];
	int btime_i[7], etime_i[7];
	double speedmin, timegap;
	int status = mb_defaults(verbose, &format, &pings_get, &lonflip, bounds,
	                         btime_i, etime_i, &speedmin, &timegap);

	if (Ctrl->F.active) format = Ctrl->F.format;
	if (Ctrl->L.active) lonflip = Ctrl->L.lonflip;
	if (Ctrl->S.active) speedmin = Ctrl->S.speedmin;
	if (Ctrl->T.active) timegap = Ctrl->T.timegap;
	if (Ctrl->R.active) for (int i = 0; i < 4; i++) bounds[i] = Ctrl->R.bounds[i];
	if (Ctrl->B.active) for (int i = 0; i < 7; i++) btime_i[i] = Ctrl->B.t[i];
	if (Ctrl->E.active) for (int i = 0; i < 7; i++) etime_i[i] = Ctrl->E.t[i];

	/* backscatter level states and acquisition parameters (--backscatter) */
	int bs_nalloc = 0;
	int *bs_sector = NULL;
	double *bs_frequency = NULL;
	double *bs_pulse_length = NULL;
	double *bs_absorption = NULL;
	double *bs_source_level = NULL;
	double *bs_receive_sensitivity = NULL;
	double *bs_tvg = NULL;
	double *bs_ss_mean = NULL;
	double *bs_rx_angle = NULL;
	int bs_pings = 0;
	int bs_pings_unavailable = 0;
	int bs_nstates = 0;
	int bs_amp_states[MBINFO_BS_STATES_MAX];
	int bs_ss_states[MBINFO_BS_STATES_MAX];
	int bs_state_pings[MBINFO_BS_STATES_MAX];
	int bs_sectors_max = 0;
	double bs_normal_min = 0.0, bs_normal_max = 0.0, bs_oblique_min = 0.0, bs_oblique_max = 0.0;
	double bs_frequency_min = 0.0, bs_frequency_max = 0.0, bs_pulse_min = 0.0, bs_pulse_max = 0.0;
	double bs_absorption_min = 0.0, bs_absorption_max = 0.0, bs_sl_min = 0.0, bs_sl_max = 0.0;
	double bs_rs_min = 0.0, bs_rs_max = 0.0, bs_calibration_min = 0.0, bs_calibration_max = 0.0;
	bool bs_normal_set = false, bs_frequency_set = false, bs_pulse_set = false, bs_absorption_set = false;
	bool bs_sl_set = false, bs_rs_set = false, bs_calibration_set = false;

	mb_path read_file;
	strcpy(read_file, Ctrl->I.active ? Ctrl->I.inputfile : "stdin");

	bool   quick = Ctrl->Q.active;
	bool   backscatter = Ctrl->A.active;
	bool   comments = Ctrl->C.active;
	bool   good_nav_only = Ctrl->G.active;
	bool   lonflip_set = Ctrl->L.active;
	int    lonflip_use = lonflip;
	bool   coverage_mask = Ctrl->M.active;
	bool   coverage_mask_bounds = Ctrl->M.bounds_set;
	int    mask_nx = Ctrl->M.nx, mask_ny = Ctrl->M.ny;
	double maskbounds[4] = {Ctrl->M.bounds[0], Ctrl->M.bounds[1], Ctrl->M.bounds[2], Ctrl->M.bounds[3]};
	bool   print_notices = Ctrl->N.active;
	bool   output_usefile = Ctrl->O.active;
	int    pings_read = Ctrl->P.active ? Ctrl->P.pings : 1;
	if (pings_read < 1) pings_read = 1;
	if (pings_read > MBINFO_MAXPINGS) pings_read = MBINFO_MAXPINGS;
	bool   bathy_in_meters = !Ctrl->W.active;
	output_format_t output_format = Ctrl->X.output_format;

	int    timbeg_i[7] = {0}, timend_i[7] = {0};
	int    notice_list[MB_NOTICE_MAX] = {0};
	int    notice_list_tot[MB_NOTICE_MAX] = {0};

	if (format == 0) mb_get_format(verbose, read_file, NULL, &format, &error);

	const double bathy_scale = bathy_in_meters ? 1.0 : (1.0 / 0.3048);
	const bool   read_datalist = (format < 0);
	bool   read_data;

	if (read_datalist || quick) pings_read = 1;

	/* Diagnostics only: the program put them on stdout below -V2, but as a module stdout is the
	   listing, which the caller receives as data. */
	FILE *stream = stderr;
		
	if (verbose == 1) {
		fprintf(stream, "\nProgram %s\n", THIS_MODULE_NAME);
		fprintf(stream, "MB-system Version %s\n", MB_VERSION);
	}

	if (verbose >= 2) {
		fprintf(stream, "\ndbg2  Program <%s>\n", THIS_MODULE_NAME);
		fprintf(stream, "dbg2  MB-system Version %s\n", MB_VERSION);
		fprintf(stream, "dbg2  Control Parameters:\n");
		fprintf(stream, "dbg2       verbose:    %d\n", verbose);
		fprintf(stream, "dbg2       format:     %d\n", format);
		fprintf(stream, "dbg2       pings:      %d\n", pings_read);
		fprintf(stream, "dbg2       lonflip:    %d\n", lonflip);
		fprintf(stream, "dbg2       bounds[0]:  %f\n", bounds[0]);
		fprintf(stream, "dbg2       bounds[1]:  %f\n", bounds[1]);
		fprintf(stream, "dbg2       bounds[2]:  %f\n", bounds[2]);
		fprintf(stream, "dbg2       bounds[3]:  %f\n", bounds[3]);
		fprintf(stream, "dbg2       btime_i[0]: %d\n", btime_i[0]);
		fprintf(stream, "dbg2       btime_i[1]: %d\n", btime_i[1]);
		fprintf(stream, "dbg2       btime_i[2]: %d\n", btime_i[2]);
		fprintf(stream, "dbg2       btime_i[3]: %d\n", btime_i[3]);
		fprintf(stream, "dbg2       btime_i[4]: %d\n", btime_i[4]);
		fprintf(stream, "dbg2       btime_i[5]: %d\n", btime_i[5]);
		fprintf(stream, "dbg2       btime_i[6]: %d\n", btime_i[6]);
		fprintf(stream, "dbg2       etime_i[0]: %d\n", etime_i[0]);
		fprintf(stream, "dbg2       etime_i[1]: %d\n", etime_i[1]);
		fprintf(stream, "dbg2       etime_i[2]: %d\n", etime_i[2]);
		fprintf(stream, "dbg2       etime_i[3]: %d\n", etime_i[3]);
		fprintf(stream, "dbg2       etime_i[4]: %d\n", etime_i[4]);
		fprintf(stream, "dbg2       etime_i[5]: %d\n", etime_i[5]);
		fprintf(stream, "dbg2       etime_i[6]: %d\n", etime_i[6]);
		fprintf(stream, "dbg2       speedmin:   %f\n", speedmin);
		fprintf(stream, "dbg2       timegap:    %f\n", timegap);
		fprintf(stream, "dbg2       good_nav:   %d\n", good_nav_only);
		fprintf(stream, "dbg2       comments:   %d\n", comments);
		fprintf(stream, "dbg2       file:       %s\n", read_file);
		fprintf(stream, "dbg2       quick:      %d\n", quick);
		fprintf(stream, "dbg2       bathy meters:%d\n", bathy_in_meters);
		fprintf(stream, "dbg2       lonflip_set:%d\n", lonflip_set);
		fprintf(stream, "dbg2       coverage:   %d\n", coverage_mask);
		if (coverage_mask) {
			fprintf(stream, "dbg2       mask_nx:    %d\n", mask_nx);
			fprintf(stream, "dbg2       mask_ny:    %d\n", mask_ny);
		}
		if (coverage_mask_bounds) {
			fprintf(stream, "dbg2       maskbounds[0]: %f\n", maskbounds[0]);
			fprintf(stream, "dbg2       maskbounds[1]: %f\n", maskbounds[1]);
			fprintf(stream, "dbg2       maskbounds[2]: %f\n", maskbounds[2]);
			fprintf(stream, "dbg2       maskbounds[3]: %f\n", maskbounds[3]);
		}
	}

	if (output_usefile) {
		char output_file[MB_PATH_MAXLINE+10];
		switch (output_format) {
		case FREE_TEXT: snprintf(output_file, sizeof (output_file), "%s.inf", read_file); break;
		case JSON:      snprintf(output_file, sizeof (output_file), "%s_inf.json", read_file); break;
		case XML:       snprintf(output_file, sizeof (output_file), "%s_inf.xml", read_file); break;
		default:        snprintf(output_file, sizeof (output_file), "%s", read_file); break;
		}
		output = mb_gmt_text_file(GMT, output_file);	/* NULL when it cannot be opened: the listing then goes out, as the program does */
	}
	if (output == NULL && (output = mb_gmt_text_begin(GMT, options)) == NULL)
		Return(API->error);

	switch (output_format) {
	case FREE_TEXT: break;
	case JSON: mb_gmt_text_put(output,"{\n"); break;
	case XML:
		mb_gmt_text_put(output,"<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n<mbinfo>\n");
		break;
	default: break;
	}

	char format_description[MB_DESCRIPTION_LENGTH];
	int pings;
	double file_weight;
	double btime_d, etime_d;
	int beams_bath_alloc = 0, beams_amp_alloc = 0, pixels_ss_alloc = 0;
	int beams_bath_max = 0, beams_amp_max = 0, pixels_ss_max = 0;
	int beams_bath = 0, beams_amp = 0, pixels_ss = 0;

	struct mbi_ping data[MBINFO_MAXPINGS];
	struct mbi_ping *datacur;
	int    time_i[7];
	double time_d, navlon, navlat, speed, heading, distance, altitude, sensordepth;
	char   *beamflag = NULL;
	double *bath = NULL, *bathlon = NULL, *bathlat = NULL;
	double *amp = NULL, *ss = NULL, *sslon = NULL, *sslat = NULL;
	char   comment[MB_COMMENT_MAXLINE];
	int    icomment = 0;

	double speed_threshold = 50.0;
	double lonmin = 0.0, lonmax = 0.0, latmin = 0.0, latmax = 0.0;
	double sdpmin = 0.0, sdpmax = 0.0, altmin = 0.0, altmax = 0.0;
	double bathmin = 0.0, bathmax = 0.0;
	double ampmin = 0.0, ampmax = 0.0, ssmin = 0.0, ssmax = 0.0;
	double bathbeg = 0.0, bathend = 0.0;
	double lonbeg = 0.0, latbeg = 0.0, lonend = 0.0, latend = 0.0;
	double spdbeg = 0.0, hdgbeg = 0.0, sdpbeg = 0.0, altbeg = 0.0;
	double spdend = 0.0, hdgend = 0.0, sdpend = 0.0, altend = 0.0;
	double timbeg = 0.0, timend = 0.0;
	int    timbeg_j[5], timend_j[5];
	double timtot = 0.0, distot = 0.0, spdavg = 0.0;
	int    irec = 0, isbtmrec = 0;
	double timbegfile = 0.0, timendpath = 0.0;
	double distotfile = 0.0, timtotfile = 0.0, spdavgfile = 0.0;
	int    irecfile = 0;
	int    ntdbeams = 0, ngdbeams = 0, nzdbeams = 0, nfdbeams = 0;
	int    ntabeams = 0, ngabeams = 0, nzabeams = 0, nfabeams = 0;
	int    ntsbeams = 0, ngsbeams = 0, nzsbeams = 0, nfsbeams = 0;
	bool   beginnav = false, beginsdp = false, beginalt = false;
	bool   beginbath = false, beginamp = false, beginss = false;
	int    nread = 0;

	int    namp, nss;
	double delta, a, b, dev, mean;
	double *bathmean = NULL, *bathvar = NULL; int *nbathvar = NULL;
	double *ampmean  = NULL, *ampvar  = NULL; int *nampvar  = NULL;
	double *ssmean   = NULL, *ssvar   = NULL; int *nssvar   = NULL;
	int    nbathtot_alloc = 0, namptot_alloc = 0, nsstot_alloc = 0;
	double *bathmeantot = NULL, *bathvartot = NULL; int *nbathvartot = NULL;
	double *ampmeantot  = NULL, *ampvartot  = NULL; int *nampvartot  = NULL;
	double *ssmeantot   = NULL, *ssvartot   = NULL; int *nssvartot   = NULL;

	double mask_dx = 0.0, mask_dy = 0.0;
	int    *mask = NULL;

	char   *fileprint;
	char   string[500];
	double speed_apparent;
	double time_d_last = 0.0;
	double val_double;
	int    pass = 0;

	int imetadata = 0;
	int meta_vessel=0, meta_institution=0, meta_platform=0, meta_sonar=0;
	int meta_sonarversion=0, meta_cruiseid=0, meta_cruisename=0;
	int meta_pi=0, meta_piinstitution=0, meta_client=0;
	int meta_svcorrected=0, meta_tidecorrected=0;
	int meta_batheditmanual=0, meta_batheditauto=0;
	int meta_rollbias=0, meta_pitchbias=0, meta_headingbias=0, meta_draft=0;

	void *datalist = NULL;

	if (!quick) {
		bool done = false;
		while (!done) {
			char path[MB_PATH_MAXLINE];
			char ppath[MB_PATH_MAXLINE] = "";
			char apath[MB_PATH_MAXLINE] = "";
			char dpath[MB_PATH_MAXLINE] = "";
			int  pstatus;
			int  astatus = 0;
			if (read_datalist) {
				const int look_processed = MB_DATALIST_LOOK_UNSET;
				if (mb_datalist_open(verbose, &datalist, read_file, look_processed, &error) != MB_SUCCESS) {
					GMT_Report(API, GMT_MSG_ERROR, "Unable to open data list file: %s\n", read_file);
					Return(GMT_ERROR_ON_FOPEN);
				}
				read_data = (mb_datalist_read3(verbose, datalist, &pstatus, path, ppath,
				                               &astatus, apath, dpath, &format,
				                               &file_weight, &error) == MB_SUCCESS);
			} else {
				strcpy(path, read_file);
				read_data = true;
				astatus = 0;
			}

			while (read_data) {
				void *mbio_ptr = NULL;
				if (mb_read_init_altnav(verbose, path, format, pings_get, lonflip, bounds,
				                        btime_i, etime_i, speedmin, timegap, astatus, apath,
				                        &mbio_ptr, &btime_d, &etime_d, &beams_bath_alloc,
				                        &beams_amp_alloc, &pixels_ss_alloc, &error) != MB_SUCCESS) {
					char *message;
					mb_error(verbose, error, &message);
					GMT_Report(API, GMT_MSG_ERROR, "mb_read_init failed: %s File: %s\n", message, path);
					Return(GMT_RUNTIME_ERROR);
				}

				/* set debug printouts if requested */
				if (Ctrl->D.active || Ctrl->K.n > 0)
					status = mb_set_debug_records(verbose, mbio_ptr, Ctrl->D.active, Ctrl->K.n, Ctrl->K.id, &error);

				memset(data, 0, MBINFO_MAXPINGS * sizeof(struct mbi_ping));
				for (int i = 0; i < pings_read; i++) {
					datacur = &data[i];
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(char),   (void **)&datacur->beamflag, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&datacur->bath, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double),  (void **)&datacur->amp, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&datacur->bathlon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&datacur->bathlat, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double),   (void **)&datacur->ss, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double),   (void **)&datacur->sslon, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double),   (void **)&datacur->sslat, &error);
				}
				if (pings_read > 1 && pass == 0) {
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathmean, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(double), (void **)&bathvar,  &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_BATHYMETRY, sizeof(int),    (void **)&nbathvar, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double),  (void **)&ampmean, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(double),  (void **)&ampvar,  &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_AMPLITUDE, sizeof(int),     (void **)&nampvar, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double),   (void **)&ssmean, &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(double),   (void **)&ssvar,  &error);
					if (error == MB_ERROR_NO_ERROR) status = mb_register_array(verbose, mbio_ptr, MB_MEM_TYPE_SIDESCAN, sizeof(int),      (void **)&nssvar, &error);
				}

				if (coverage_mask && (coverage_mask_bounds || pass == 1)) {
					if (pass == 1) {
						maskbounds[0] = lonmin; maskbounds[1] = lonmax;
						maskbounds[2] = latmin; maskbounds[3] = latmax;
					}
					if (mask_nx > 1 && mask_ny <= 0) {
						if ((maskbounds[1] - maskbounds[0]) > (maskbounds[3] - maskbounds[2])) {
							mask_ny = mask_nx * (maskbounds[3] - maskbounds[2]) / (maskbounds[1] - maskbounds[0]);
						} else {
							mask_ny = mask_nx;
							mask_nx = mask_ny * (maskbounds[1] - maskbounds[0]) / (maskbounds[3] - maskbounds[2]);
							if (mask_ny < 2) mask_ny = 2;
						}
					}
					if (mask_nx < 2) mask_nx = 2;
					if (mask_ny < 2) mask_ny = 2;
					mask_dx = (maskbounds[1] - maskbounds[0]) / mask_nx;
					mask_dy = (maskbounds[3] - maskbounds[2]) / mask_ny;
					status = mb_mallocd(verbose, __FILE__, __LINE__, mask_nx * mask_ny * sizeof(int), (void **)&mask, &error);
				}

				if (error != MB_ERROR_NO_ERROR) {
					char *message;
					mb_error(verbose, error, &message);
					GMT_Report(API, GMT_MSG_ERROR, "MBIO Error allocating data arrays: %s\n", message);
					Return(GMT_RUNTIME_ERROR);
				}

				irecfile = 0;
				distotfile = 0.0;
				timtotfile = 0.0;
				spdavgfile = 0.0;
				if (pass == 0 && pings_read > 1) {
					for (int i = 0; i < beams_bath_alloc; i++) { bathmean[i] = 0.0; bathvar[i] = 0.0; nbathvar[i] = 0; }
					for (int i = 0; i < beams_amp_alloc; i++)  { ampmean[i]  = 0.0; ampvar[i]  = 0.0; nampvar[i]  = 0; }
					for (int i = 0; i < pixels_ss_alloc; i++)  { ssmean[i]   = 0.0; ssvar[i]   = 0.0; nssvar[i]   = 0; }
				}
				if (coverage_mask && (coverage_mask_bounds || pass == 1))
					for (int i = 0; i < mask_nx * mask_ny; i++) mask[i] = 0;

				meta_vessel = meta_institution = meta_platform = meta_sonar = 0;
				meta_sonarversion = meta_cruiseid = meta_cruisename = 0;
				meta_pi = meta_piinstitution = meta_client = 0;
				meta_svcorrected = meta_tidecorrected = 0;
				meta_batheditmanual = meta_batheditauto = 0;
				meta_rollbias = meta_pitchbias = meta_headingbias = meta_draft = 0;

				if (pass == 0) {
					if (strrchr(path, '/') == NULL) fileprint = path;
					else                            fileprint = strrchr(path, '/') + 1;
					mb_format_description(verbose, &format, format_description, &error);
					switch (output_format) {
					case JSON: {
						mb_gmt_text_put(output,"\"file_info\": {\n");
						mb_gmt_text_put(output,"\"swath_data_file\": \"%s\",\n", fileprint);
						mb_gmt_text_put(output,"\"mbio_data_format_id\": \"%d\",\n", format);
						size_t len1 = strspn(format_description, "Formatname: ");
						size_t len2 = strcspn(&format_description[len1], "\n");
						strncpy(string, &format_description[len1], len2); string[len2] = '\0';
						mb_gmt_text_put(output,"\"format_name\": \"%s\",\n", string);
						len1 += len2 + 1;
						len1 += strspn(&format_description[len1], "InformalDescription: ");
						len2 = strcspn(&format_description[len1], "\n");
						strncpy(string, &format_description[len1], len2); string[len2] = '\0';
						mb_gmt_text_put(output,"\"informal_description\": \"%s\",\n", string);
						len1 += len2 + 1;
						len1 += strspn(&format_description[len1], "Attributes: ");
						format_description[strlen(format_description) - 1] = '\0';
						for (len2 = len1; len2 <= strlen(format_description); len2++)
							if (format_description[len2] == 10) format_description[len2] = ';';
						mb_gmt_text_put(output,"\"attributes\": \"%s\"\n", &format_description[len1]);
						mb_gmt_text_put(output,"},\n");
						break;
					}
					case XML: {
						mb_gmt_text_put(output,"\t<file_info>\n");
						mb_gmt_text_put(output,"\t\t<swath_data_file>%s</swath_data_file>\n", fileprint);
						mb_gmt_text_put(output,"\t\t<mbio_data_format_id>%d</mbio_data_format_id>\n", format);
						size_t len1 = strspn(format_description, "Formatname: ");
						size_t len2 = strcspn(&format_description[len1], "\n");
						strncpy(string, &format_description[len1], len2); string[len2] = '\0';
						mb_gmt_text_put(output,"\t\t<format_name>%s</format_name>\n", string);
						len1 += len2 + 1;
						len1 += strspn(&format_description[len1], "InformalDescription: ");
						len2 = strcspn(&format_description[len1], "\n");
						strncpy(string, &format_description[len1], len2); string[len2] = '\0';
						mb_gmt_text_put(output,"\t\t<informal_description>%s</informal_description>\n", string);
						len1 += len2 + 1;
						len1 += strspn(&format_description[len1], "Attributes: ");
						format_description[strlen(format_description) - 1] = '\0';
						for (len2 = len1; len2 <= strlen(format_description); len2++)
							if (format_description[len2] == 10) format_description[len2] = ' ';
						mb_gmt_text_put(output,"\t\t<attributes>%s</attributes>\n", &format_description[len1]);
						mb_gmt_text_put(output,"\t</file_info>\n");
						break;
					}
					case FREE_TEXT:
					default:
						mb_gmt_text_put(output,"\nSwath Data File:      %s\n", fileprint);
						mb_gmt_text_put(output,"MBIO Data Format ID:  %d\n", format);
						mb_gmt_text_put(output,"%s", format_description);
						break;
					}
				}

				while (error <= MB_ERROR_NO_ERROR) {
					nread = 0;
					error = MB_ERROR_NO_ERROR;
					while (nread < pings_read && error == MB_ERROR_NO_ERROR) {
						int kind;
						datacur = &data[nread];
						status = mb_read(verbose, mbio_ptr, &kind, &pings, time_i, &time_d, &navlon, &navlat,
						                 &speed, &heading, &distance, &altitude, &sensordepth,
						                 &beams_bath, &beams_amp, &pixels_ss, datacur->beamflag,
						                 datacur->bath, datacur->amp, datacur->bathlon, datacur->bathlat,
						                 datacur->ss, datacur->sslon, datacur->sslat, comment, &error);

						beamflag = datacur->beamflag;
						bath = datacur->bath; amp = datacur->amp;
						bathlon = datacur->bathlon; bathlat = datacur->bathlat;
						ss = datacur->ss; sslon = datacur->sslon; sslat = datacur->sslat;

						if (pass == 0 && (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP)) {
							irec++; irecfile++; nread++;
						}

						/* accumulate backscatter level states and acquisition parameters */
						if (backscatter && pass == 0 && kind == MB_DATA_DATA
								&& (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP)) {
							void *bs_store_ptr = ((struct mb_io_struct *)mbio_ptr)->store_data;
							int bs_kind = MB_DATA_NONE;
							int bs_nbeams = 0;
							int amp_state = MB_RADIO_UNKNOWN;
							int ss_state = MB_RADIO_UNKNOWN;
							double bsn = NAN, bso = NAN, crossover = NAN, range_normal = NAN, calibration = NAN, soundspeed = NAN;
							int bs_error = MB_ERROR_NO_ERROR;
							int bs_status = MB_FAILURE;
							for (int attempt = 0; attempt < 2; attempt++) {
								bs_status = mb_extract_radiometry(verbose, mbio_ptr, bs_store_ptr, bs_nalloc, &bs_kind, &bs_nbeams,
																									&amp_state, &ss_state, &bsn, &bso, &crossover, &range_normal,
																									&calibration, &soundspeed, bs_sector, bs_frequency, bs_pulse_length, bs_absorption,
																									bs_source_level, bs_receive_sensitivity, bs_tvg, bs_ss_mean,
																									bs_rx_angle, &bs_error);
								if (bs_status == MB_SUCCESS || bs_error != MB_ERROR_BAD_PARAMETER || bs_nbeams <= bs_nalloc)
									break;
								/* enlarge the per beam arrays and try again */
								bs_nalloc = 0;
								int alloc_error = MB_ERROR_NO_ERROR;
								if (mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(int), (void **)&bs_sector, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_frequency, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_pulse_length, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_absorption, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_source_level, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_receive_sensitivity, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_tvg, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_ss_mean, &alloc_error) == MB_SUCCESS
										&& mb_reallocd(verbose, __FILE__, __LINE__, bs_nbeams * sizeof(double), (void **)&bs_rx_angle, &alloc_error) == MB_SUCCESS)
									bs_nalloc = bs_nbeams;
								else
									break;
							}
							if (bs_status != MB_SUCCESS) {
								if (bs_error == MB_ERROR_BAD_SYSTEM)
									bs_pings_unavailable++;
							}
							else {
								bs_pings++;
								int istate = 0;
								while (istate < bs_nstates && (bs_amp_states[istate] != amp_state || bs_ss_states[istate] != ss_state))
									istate++;
								if (istate == bs_nstates && bs_nstates < MBINFO_BS_STATES_MAX) {
									bs_amp_states[istate] = amp_state;
									bs_ss_states[istate] = ss_state;
									bs_state_pings[istate] = 0;
									bs_nstates++;
								}
								if (istate < bs_nstates)
									bs_state_pings[istate]++;
								if (isfinite(bsn) && isfinite(bso)) {
									bs_normal_min = bs_normal_set ? MIN(bs_normal_min, bsn) : bsn;
									bs_normal_max = bs_normal_set ? MAX(bs_normal_max, bsn) : bsn;
									bs_oblique_min = bs_normal_set ? MIN(bs_oblique_min, bso) : bso;
									bs_oblique_max = bs_normal_set ? MAX(bs_oblique_max, bso) : bso;
									bs_normal_set = true;
								}
								if (isfinite(calibration)) {
									bs_calibration_min = bs_calibration_set ? MIN(bs_calibration_min, calibration) : calibration;
									bs_calibration_max = bs_calibration_set ? MAX(bs_calibration_max, calibration) : calibration;
									bs_calibration_set = true;
								}
								for (int i = 0; i < bs_nbeams; i++) {
									bs_sectors_max = MAX(bs_sectors_max, bs_sector[i] + 1);
									if (isfinite(bs_frequency[i]) && bs_frequency[i] > 0.0) {
										bs_frequency_min = bs_frequency_set ? MIN(bs_frequency_min, bs_frequency[i]) : bs_frequency[i];
										bs_frequency_max = bs_frequency_set ? MAX(bs_frequency_max, bs_frequency[i]) : bs_frequency[i];
										bs_frequency_set = true;
									}
									if (isfinite(bs_pulse_length[i]) && bs_pulse_length[i] > 0.0) {
										bs_pulse_min = bs_pulse_set ? MIN(bs_pulse_min, bs_pulse_length[i]) : bs_pulse_length[i];
										bs_pulse_max = bs_pulse_set ? MAX(bs_pulse_max, bs_pulse_length[i]) : bs_pulse_length[i];
										bs_pulse_set = true;
									}
									if (isfinite(bs_absorption[i]) && bs_absorption[i] > 0.0) {
										bs_absorption_min = bs_absorption_set ? MIN(bs_absorption_min, bs_absorption[i]) : bs_absorption[i];
										bs_absorption_max = bs_absorption_set ? MAX(bs_absorption_max, bs_absorption[i]) : bs_absorption[i];
										bs_absorption_set = true;
									}
									if (isfinite(bs_source_level[i]) && bs_source_level[i] != 0.0) {
										bs_sl_min = bs_sl_set ? MIN(bs_sl_min, bs_source_level[i]) : bs_source_level[i];
										bs_sl_max = bs_sl_set ? MAX(bs_sl_max, bs_source_level[i]) : bs_source_level[i];
										bs_sl_set = true;
									}
									if (isfinite(bs_receive_sensitivity[i]) && bs_receive_sensitivity[i] != 0.0) {
										bs_rs_min = bs_rs_set ? MIN(bs_rs_min, bs_receive_sensitivity[i]) : bs_receive_sensitivity[i];
										bs_rs_max = bs_rs_set ? MAX(bs_rs_max, bs_receive_sensitivity[i]) : bs_receive_sensitivity[i];
										bs_rs_set = true;
									}
								}
							}
						}

						/* comments */
						if (pass == 0 && error == MB_ERROR_COMMENT && comments) {
							if (strncmp(comment, "META", 4) != 0) {
								if (icomment == 0 && output_format == FREE_TEXT) {
									mb_gmt_text_put(output,"\nComments in file %s:\n", path);
									icomment++;
								}
								switch (output_format) {
								case FREE_TEXT: mb_gmt_text_put(output,"  %s\n", comment); break;
								case JSON:      mb_gmt_text_put(output,"\"comment\": \"%s\",\n", comment); break;
								case XML:       mb_gmt_text_put(output,"\t<comment>%s</comment>\n", comment); break;
								default: break;
								}
							}
						}

						/* metadata */
						if (pass == 0 && error == MB_ERROR_COMMENT && strncmp(comment, "META", 4) == 0) {
							if (output_format == FREE_TEXT) {
								if (imetadata == 0) { mb_gmt_text_put(output,"\nMetadata:\n"); imetadata++; }
								if (strncmp(comment, "METAVESSEL:", 11) == 0)        { if (meta_vessel == 0)        mb_gmt_text_put(output,"Vessel:                 %s\n", &comment[11]); meta_vessel++; }
								else if (strncmp(comment, "METAINSTITUTION:", 16) == 0) { if (meta_institution == 0)  mb_gmt_text_put(output,"Institution:            %s\n", &comment[16]); meta_institution++; }
								else if (strncmp(comment, "METAPLATFORM:", 13) == 0)    { if (meta_platform == 0)     mb_gmt_text_put(output,"Platform:               %s\n", &comment[13]); meta_platform++; }
								else if (strncmp(comment, "METASONARVERSION:", 17) == 0){ if (meta_sonarversion == 0) mb_gmt_text_put(output,"Sonar Version:          %s\n", &comment[17]); meta_sonarversion++; }
								else if (strncmp(comment, "METASONAR:", 10) == 0)       { if (meta_sonar == 0)        mb_gmt_text_put(output,"Sonar:                  %s\n", &comment[10]); meta_sonar++; }
								else if (strncmp(comment, "METACRUISEID:", 13) == 0)    { if (meta_cruiseid == 0)     mb_gmt_text_put(output,"Cruise ID:              %s\n", &comment[13]); meta_cruiseid++; }
								else if (strncmp(comment, "METACRUISENAME:", 15) == 0)  { if (meta_cruisename == 0)   mb_gmt_text_put(output,"Cruise Name:            %s\n", &comment[15]); meta_cruisename++; }
								else if (strncmp(comment, "METAPI:", 7) == 0)           { if (meta_pi == 0)           mb_gmt_text_put(output,"PI:                     %s\n", &comment[7]); meta_pi++; }
								else if (strncmp(comment, "METAPIINSTITUTION:", 18) == 0){ if (meta_piinstitution == 0) mb_gmt_text_put(output,"PI Institution:         %s\n", &comment[18]); meta_piinstitution++; }
								else if (strncmp(comment, "METACLIENT:", 11) == 0)      { if (meta_client == 0)       mb_gmt_text_put(output,"Client:                 %s\n", &comment[11]); meta_client++; }
								else if (strncmp(comment, "METASVCORRECTED:", 16) == 0) {
									if (meta_svcorrected == 0) { int v; sscanf(comment, "METASVCORRECTED:%d", &v);
										mb_gmt_text_put(output,"Corrected Depths:       %s\n", v ? "YES" : "NO"); }
									meta_svcorrected++;
								}
								else if (strncmp(comment, "METATIDECORRECTED:", 18) == 0) {
									if (meta_tidecorrected == 0) { int v; sscanf(comment, "METATIDECORRECTED:%d", &v);
										mb_gmt_text_put(output,"Tide Corrected:         %s\n", v ? "YES" : "NO"); }
									meta_tidecorrected++;
								}
								else if (strncmp(comment, "METABATHEDITMANUAL:", 19) == 0) {
									if (meta_batheditmanual == 0) { int v; sscanf(comment, "METABATHEDITMANUAL:%d", &v);
										mb_gmt_text_put(output,"Depths Manually Edited: %s\n", v ? "YES" : "NO"); }
									meta_batheditmanual++;
								}
								else if (strncmp(comment, "METABATHEDITAUTO:", 17) == 0) {
									if (meta_batheditauto == 0) { int v; sscanf(comment, "METABATHEDITAUTO:%d", &v);
										mb_gmt_text_put(output,"Depths Auto-Edited:     %s\n", v ? "YES" : "NO"); }
									meta_batheditauto++;
								}
								else if (strncmp(comment, "METAROLLBIAS:", 13) == 0)    { if (meta_rollbias == 0) { sscanf(comment, "METAROLLBIAS:%lf", &val_double); mb_gmt_text_put(output,"Roll Bias:              %f degrees\n", val_double); } meta_rollbias++; }
								else if (strncmp(comment, "METAPITCHBIAS:", 14) == 0)   { if (meta_pitchbias == 0){ sscanf(comment, "METAPITCHBIAS:%lf", &val_double); mb_gmt_text_put(output,"Pitch Bias:             %f degrees\n", val_double); } meta_pitchbias++; }
								else if (strncmp(comment, "METAHEADINGBIAS:", 16) == 0) { if (meta_headingbias == 0){ sscanf(comment, "METAHEADINGBIAS:%lf", &val_double); mb_gmt_text_put(output,"Heading Bias:           %f degrees\n", val_double); } meta_headingbias++; }
								else if (strncmp(comment, "METADRAFT:", 10) == 0)       { if (meta_draft == 0)    { sscanf(comment, "METADRAFT:%lf", &val_double); mb_gmt_text_put(output,"Draft:                  %f m\n", val_double); } meta_draft++; }
							}
							else if (output_format == JSON) {
								if      (strncmp(comment, "METAVESSEL:", 11) == 0)        emit_meta_json(output, &meta_vessel, "vessel", &comment[11]);
								else if (strncmp(comment, "METAINSTITUTION:", 16) == 0)   emit_meta_json(output, &meta_institution, "institution", &comment[16]);
								else if (strncmp(comment, "METAPLATFORM:", 13) == 0)      emit_meta_json(output, &meta_platform, "platform", &comment[13]);
								else if (strncmp(comment, "METASONARVERSION:", 17) == 0)  emit_meta_json(output, &meta_sonarversion, "sonar_version", &comment[17]);
								else if (strncmp(comment, "METASONAR:", 10) == 0)         emit_meta_json(output, &meta_sonar, "sonar", &comment[10]);
								else if (strncmp(comment, "METACRUISEID:", 13) == 0)      emit_meta_json(output, &meta_cruiseid, "cruise_id", &comment[13]);
								else if (strncmp(comment, "METACRUISENAME:", 15) == 0)    emit_meta_json(output, &meta_cruisename, "cruise_name", &comment[15]);
								else if (strncmp(comment, "METAPI:", 7) == 0)             emit_meta_json(output, &meta_pi, "pi", &comment[7]);
								else if (strncmp(comment, "METAPIINSTITUTION:", 18) == 0) emit_meta_json(output, &meta_piinstitution, "pi_institution", &comment[18]);
								else if (strncmp(comment, "METACLIENT:", 11) == 0)        emit_meta_json(output, &meta_client, "client", &comment[11]);
								else if (strncmp(comment, "METASVCORRECTED:", 16) == 0)   { if (meta_svcorrected == 0)   { int v; sscanf(comment, "METASVCORRECTED:%d", &v);   mb_gmt_text_put(output,"\"corrected_depths\": \"%s\",\n", v ? "YES" : "NO"); } meta_svcorrected++; }
								else if (strncmp(comment, "METATIDECORRECTED:", 18) == 0) { if (meta_tidecorrected == 0) { int v; sscanf(comment, "METATIDECORRECTED:%d", &v); mb_gmt_text_put(output,"\"tide_corrected\": \"%s\",\n", v ? "YES" : "NO"); } meta_tidecorrected++; }
								else if (strncmp(comment, "METABATHEDITMANUAL:", 19) == 0){ if (meta_batheditmanual == 0){ int v; sscanf(comment, "METABATHEDITMANUAL:%d", &v); mb_gmt_text_put(output,"\"depths_manually_edited\": \"%s\",\n", v ? "YES" : "NO"); } meta_batheditmanual++; }
								else if (strncmp(comment, "METABATHEDITAUTO:", 17) == 0)  { if (meta_batheditauto == 0)  { int v; sscanf(comment, "METABATHEDITAUTO:%d", &v);   mb_gmt_text_put(output,"\"depths_auto-edited\": \"%s\",\n", v ? "YES" : "NO"); } meta_batheditauto++; }
								else if (strncmp(comment, "METAROLLBIAS:", 13) == 0)      { if (meta_rollbias == 0)      { sscanf(comment, "METAROLLBIAS:%lf", &val_double);     mb_gmt_text_put(output,"\"roll_bias\": \"%f\",\n", val_double); } meta_rollbias++; }
								else if (strncmp(comment, "METAPITCHBIAS:", 14) == 0)     { if (meta_pitchbias == 0)     { sscanf(comment, "METAPITCHBIAS:%lf", &val_double);    mb_gmt_text_put(output,"\"pitch_bias\": \"%f\",\n", val_double); } meta_pitchbias++; }
								else if (strncmp(comment, "METAHEADINGBIAS:", 16) == 0)   { if (meta_headingbias == 0)   { sscanf(comment, "METAHEADINGBIAS:%lf", &val_double);  mb_gmt_text_put(output,"\"heading_bias\": \"%f\",\n", val_double); } meta_headingbias++; }
								else if (strncmp(comment, "METADRAFT:", 10) == 0)         { if (meta_draft == 0)         { sscanf(comment, "METADRAFT:%lf", &val_double);        mb_gmt_text_put(output,"\"draft\": \"%f\",\n", val_double); } meta_draft++; }
							}
							else if (output_format == XML) {
								if (imetadata == 0) { mb_gmt_text_put(output,"\t<metadata>\n"); imetadata++; }
								if      (strncmp(comment, "METAVESSEL:", 11) == 0)        { if (meta_vessel == 0)        mb_gmt_text_put(output,"\t\t<vessel>%s</vessel>\n", &comment[11]); meta_vessel++; }
								else if (strncmp(comment, "METAINSTITUTION:", 16) == 0)   { if (meta_institution == 0)   mb_gmt_text_put(output,"\t\t<institution>%s</institution>\n", &comment[16]); meta_institution++; }
								else if (strncmp(comment, "METAPLATFORM:", 13) == 0)      { if (meta_platform == 0)      mb_gmt_text_put(output,"\t\t<platform>%s</platform>\n", &comment[13]); meta_platform++; }
								else if (strncmp(comment, "METASONARVERSION:", 17) == 0)  { if (meta_sonarversion == 0)  mb_gmt_text_put(output,"\t\t<sonar_version>%s</sonar_version>\n", &comment[17]); meta_sonarversion++; }
								else if (strncmp(comment, "METASONAR:", 10) == 0)         { if (meta_sonar == 0)         mb_gmt_text_put(output,"\t\t<sonar>%s</sonar>\n", &comment[10]); meta_sonar++; }
								else if (strncmp(comment, "METACRUISEID:", 13) == 0)      { if (meta_cruiseid == 0)      mb_gmt_text_put(output,"\t\t<cruise_id>%s</cruise_id>\n", &comment[13]); meta_cruiseid++; }
								else if (strncmp(comment, "METACRUISENAME:", 15) == 0)    { if (meta_cruisename == 0)    mb_gmt_text_put(output,"\t\t<cruise_name>%s</cruise_name>\n", &comment[15]); meta_cruisename++; }
								else if (strncmp(comment, "METAPI:", 7) == 0)             { if (meta_pi == 0)            mb_gmt_text_put(output,"\t\t<pi>%s</pi>\n", &comment[7]); meta_pi++; }
								else if (strncmp(comment, "METAPIINSTITUTION:", 18) == 0) { if (meta_piinstitution == 0) mb_gmt_text_put(output,"\t\t<pi_institution>%s</pi_institution>\n", &comment[18]); meta_piinstitution++; }
								else if (strncmp(comment, "METACLIENT:", 11) == 0)        { if (meta_client == 0)        mb_gmt_text_put(output,"\t\t<client>%s</client>\n", &comment[11]); meta_client++; }
								else if (strncmp(comment, "METASVCORRECTED:", 16) == 0)   { if (meta_svcorrected == 0)   { int v; sscanf(comment, "METASVCORRECTED:%d", &v);   mb_gmt_text_put(output,"\t\t<corrected_depths>%s</corrected_depths>\n", v ? "YES" : "NO"); } meta_svcorrected++; }
								else if (strncmp(comment, "METATIDECORRECTED:", 18) == 0) { if (meta_tidecorrected == 0) { int v; sscanf(comment, "METATIDECORRECTED:%d", &v); mb_gmt_text_put(output,"\t\t<tide_corrected>%s</tide_corrected>\n", v ? "YES" : "NO"); } meta_tidecorrected++; }
								else if (strncmp(comment, "METABATHEDITMANUAL:", 19) == 0){ if (meta_batheditmanual == 0){ int v; sscanf(comment, "METABATHEDITMANUAL:%d", &v); mb_gmt_text_put(output,"\t\t<depths_manually_edited>%s</depths_manually_edited>\n", v ? "YES" : "NO"); } meta_batheditmanual++; }
								else if (strncmp(comment, "METABATHEDITAUTO:", 17) == 0)  { if (meta_batheditauto == 0)  { int v; sscanf(comment, "METABATHEDITAUTO:%d", &v);   mb_gmt_text_put(output,"\t\t<depths_auto_edited>%s</depths_auto_edited>\n", v ? "YES" : "NO"); } meta_batheditauto++; }
								else if (strncmp(comment, "METAROLLBIAS:", 13) == 0)      { if (meta_rollbias == 0)      { sscanf(comment, "METAROLLBIAS:%lf", &val_double);     mb_gmt_text_put(output,"\t\t<roll_bias>%f</roll_bias>\n", val_double); } meta_rollbias++; }
								else if (strncmp(comment, "METAPITCHBIAS:", 14) == 0)     { if (meta_pitchbias == 0)     { sscanf(comment, "METAPITCHBIAS:%lf", &val_double);    mb_gmt_text_put(output,"\t\t<pitch_bias>%f</pitch_bias>\n", val_double); } meta_pitchbias++; }
								else if (strncmp(comment, "METAHEADINGBIAS:", 16) == 0)   { if (meta_headingbias == 0)   { sscanf(comment, "METAHEADINGBIAS:%lf", &val_double);  mb_gmt_text_put(output,"\t\t<heading_bias>%f</heading_bias>\n", val_double); } meta_headingbias++; }
								else if (strncmp(comment, "METADRAFT:", 10) == 0)         { if (meta_draft == 0)         { sscanf(comment, "METADRAFT:%lf", &val_double);        mb_gmt_text_put(output,"\t\t<draft>%fm</draft>\n\t</metadata>\n", val_double); } meta_draft++; }
							}
						}

						if (beams_bath > beams_bath_max) beams_bath_max = beams_bath;
						if (beams_amp > beams_amp_max)   beams_amp_max  = beams_amp;
						if (pixels_ss > pixels_ss_max)   pixels_ss_max  = pixels_ss;

						if (pass == 0 && (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP)) {
							ntdbeams += beams_bath;
							ntabeams += beams_amp;
							ntsbeams += pixels_ss;

							if (!lonflip_set && (navlon != 0.0 || navlat != 0.0)) {
								lonflip_set = true;
								if      (navlon < -270.0)                  lonflip_use = 0;
								else if (navlon >= -270.0 && navlon < -90.0) lonflip_use = -1;
								else if (navlon >= -90.0  && navlon < 90.0)  lonflip_use = 0;
								else if (navlon >= 90.0   && navlon < 270.0) lonflip_use = 1;
								else if (navlon >= 270.0)                  lonflip_use = 0;
								if (lonflip_use != lonflip) {
									struct mb_io_struct *mb_io_ptr = (struct mb_io_struct *)mbio_ptr;
									mb_io_ptr->lonflip = lonflip_use;
									lonflip = lonflip_use;
									if (lonflip_use == -1) {
										if (navlon > 0.0) navlon -= 360.0;
										for (int i = 0; i < beams_bath; i++) if (bathlon[i] > 0.0) bathlon[i] -= 360.0;
										for (int i = 0; i < pixels_ss; i++) if (sslon[i] > 0.0) sslon[i] -= 360.0;
									} else if (lonflip_use == 1) {
										if (navlon < 0.0) navlon += 360.0;
										for (int i = 0; i < beams_bath; i++) if (bathlon[i] < 0.0) bathlon[i] += 360.0;
										for (int i = 0; i < pixels_ss; i++) if (sslon[i] < 0.0) sslon[i] += 360.0;
									} else {
										if (navlon < -180.0) navlon += 360.0;
										if (navlon >  180.0) navlon -= 360.0;
										for (int i = 0; i < beams_bath; i++) { if (bathlon[i] < -180.0) bathlon[i] += 360.0; if (bathlon[i] > 180.0) bathlon[i] -= 360.0; }
										for (int i = 0; i < pixels_ss; i++) { if (sslon[i] < -180.0) sslon[i] += 360.0; if (sslon[i] > 180.0) sslon[i] -= 360.0; }
									}
								}
							}

							if (irec == 1) {
								if (beams_bath > 0) {
									if (mb_beam_ok(beamflag[beams_bath / 2])) bathbeg = bath[beams_bath / 2];
									else                                       bathbeg = altitude + sensordepth;
								}
								lonbeg = navlon; latbeg = navlat;
								timbeg = time_d; timbegfile = time_d;
								for (int i = 0; i < 7; i++) timbeg_i[i] = time_i[i];
								spdbeg = speed; hdgbeg = heading; sdpbeg = sensordepth; altbeg = altitude;
							} else if (good_nav_only) {
								if (lonbeg == 0.0 && latbeg == 0.0 && navlon != 0.0 && navlat != 0.0) {
									lonbeg = navlon;
									if (beams_bath > 0) {
										if (mb_beam_ok(beamflag[beams_bath / 2])) bathbeg = bath[beams_bath / 2];
										else                                       bathbeg = altitude + sensordepth;
									}
									latbeg = navlat;
									if (spdbeg == 0.0 && speed != 0.0)         spdbeg = speed;
									if (hdgbeg == 0.0 && heading != 0.0)       hdgbeg = heading;
									if (sdpbeg == 0.0 && sensordepth != 0.0)   sdpbeg = sensordepth;
									if (altbeg == 0.0 && altitude != 0.0)      altbeg = altitude;
								}
							}

							if (beams_bath > 0) {
								if (mb_beam_ok(beamflag[beams_bath / 2])) bathend = bath[beams_bath / 2];
								else                                       bathend = altitude + sensordepth;
							}
							lonend = navlon; latend = navlat;
							spdend = speed; hdgend = heading; sdpend = sensordepth; altend = altitude;
							timend = time_d; timendpath = time_d;
							for (int i = 0; i < 7; i++) timend_i[i] = time_i[i];

							speed_apparent = 3600.0 * distance / (time_d - time_d_last);
							bool good_nav = true;
							if (good_nav_only) {
								if ((navlon > -0.005 && navlon < 0.005) && (navlat > -0.005 && navlat < 0.005)) good_nav = false;
								else if (beginnav && speed_apparent >= speed_threshold)                          good_nav = false;
							}
							if (!good_nav_only || (good_nav && speed_apparent < speed_threshold)) {
								distot += distance; distotfile += distance;
							}

							if (!beginnav && good_nav) {
								lonmin = lonmax = navlon; latmin = latmax = navlat; beginnav = true;
							}
							if (!beginsdp && sensordepth > 0.0) { sdpmin = sdpmax = sensordepth; beginsdp = true; }
							if (!beginalt && altitude > 0.0)    { altmin = altmax = altitude;   beginalt = true; }
							if (!beginbath && beams_bath > 0)
								for (int i = 0; i < beams_bath; i++)
									if (mb_beam_ok(beamflag[i])) { bathmin = bathmax = bath[i]; beginbath = true; }
							if (!beginamp && beams_amp > 0)
								for (int i = 0; i < beams_amp; i++)
									if (mb_beam_ok(beamflag[i])) { ampmin = ampmax = amp[i]; beginamp = true; }
							if (!beginss && pixels_ss > 0)
								for (int i = 0; i < pixels_ss; i++)
									if (ss[i] > MB_SIDESCAN_NULL) { ssmin = ssmax = ss[i]; beginss = true; }

							if (good_nav && beginnav) {
								if (navlon < lonmin) lonmin = navlon; if (navlon > lonmax) lonmax = navlon;
								if (navlat < latmin) latmin = navlat; if (navlat > latmax) latmax = navlat;
							}
							if (beginsdp) {
								if (sensordepth < sdpmin) sdpmin = sensordepth; if (sensordepth > sdpmax) sdpmax = sensordepth;
							}
							if (beginalt) {
								if (altitude < altmin) altmin = altitude; if (altitude > altmax) altmax = altitude;
							}
							for (int i = 0; i < beams_bath; i++) {
								if (mb_beam_ok(beamflag[i])) {
									if (good_nav && beginnav) {
										if (bathlon[i] < lonmin) lonmin = bathlon[i]; if (bathlon[i] > lonmax) lonmax = bathlon[i];
										if (bathlat[i] < latmin) latmin = bathlat[i]; if (bathlat[i] > latmax) latmax = bathlat[i];
									}
									if (bath[i] < bathmin) bathmin = bath[i]; if (bath[i] > bathmax) bathmax = bath[i];
									ngdbeams++;
								} else if (beamflag[i] == MB_FLAG_NULL) nzdbeams++;
								  else                                   nfdbeams++;
							}
							for (int i = 0; i < beams_amp; i++) {
								if (mb_beam_ok(beamflag[i])) {
									if (amp[i] < ampmin) ampmin = amp[i]; if (amp[i] > ampmax) ampmax = amp[i];
									ngabeams++;
								} else if (beamflag[i] == MB_FLAG_NULL) nzabeams++;
								  else                                   nfabeams++;
							}
							for (int i = 0; i < pixels_ss; i++) {
								if (ss[i] > MB_SIDESCAN_NULL) {
									if (good_nav && beginnav) {
										if (sslon[i] < lonmin) lonmin = sslon[i]; if (sslon[i] > lonmax) lonmax = sslon[i];
										if (sslat[i] < latmin) latmin = sslat[i]; if (sslat[i] > latmax) latmax = sslat[i];
									}
									if (ss[i] < ssmin) ssmin = ss[i]; if (ss[i] > ssmax) ssmax = ss[i];
									ngsbeams++;
								} else if (ss[i] == 0.0) nzsbeams++;
								  else                   nfsbeams++;
							}
							time_d_last = time_d;
						}

						if ((coverage_mask && (coverage_mask_bounds || pass == 1))
						    && (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP)) {
							int ix = (int)((navlon - maskbounds[0]) / mask_dx);
							int iy = (int)((navlat - maskbounds[2]) / mask_dy);
							if (ix >= 0 && ix < mask_nx && iy >= 0 && iy < mask_ny) mask[ix + iy * mask_nx] = 1;
							for (int i = 0; i < beams_bath; i++) {
								if (mb_beam_ok(beamflag[i])) {
									ix = (int)((bathlon[i] - maskbounds[0]) / mask_dx);
									iy = (int)((bathlat[i] - maskbounds[2]) / mask_dy);
									if (ix >= 0 && ix < mask_nx && iy >= 0 && iy < mask_ny) mask[ix + iy * mask_nx] = 1;
								}
							}
							for (int i = 0; i < pixels_ss; i++) {
								if (ss[i] > MB_SIDESCAN_NULL) {
									ix = (int)((sslon[i] - maskbounds[0]) / mask_dx);
									iy = (int)((sslat[i] - maskbounds[2]) / mask_dy);
									if (ix >= 0 && ix < mask_nx && iy >= 0 && iy < mask_ny) mask[ix + iy * mask_nx] = 1;
								}
							}
						}

						if (pass == 0 && (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP)) {
							if (navlon == 0.0 || navlat == 0.0) mb_notice_log_problem(verbose, mbio_ptr, MB_PROBLEM_ZERO_NAV);
							else if (beginnav && speed_apparent >= speed_threshold) mb_notice_log_problem(verbose, mbio_ptr, MB_PROBLEM_TOO_FAST);
							for (int i = 0; i < beams_bath; i++)
								if (mb_beam_ok(beamflag[i]) && bath[i] > 11000.0)
									mb_notice_log_problem(verbose, mbio_ptr, MB_PROBLEM_TOO_DEEP);
						}
					}

					if (verbose >= 2) {
						fprintf(stream, "\ndbg2  Reading loop finished in program <%s>\n", THIS_MODULE_NAME);
						fprintf(stream, "dbg2       status:     %d\n", status);
						fprintf(stream, "dbg2       error:      %d\n", error);
						fprintf(stream, "dbg2       nread:      %d\n", nread);
						fprintf(stream, "dbg2       pings_read: %d\n", pings_read);
					}

					/* variance */
					if (pass == 0 && pings_read > 2 && nread == pings_read &&
					    (error == MB_ERROR_NO_ERROR || error == MB_ERROR_TIME_GAP)) {
						for (int i = 0; i < beams_bath; i++) {
							int nbath = 0;
							double sumx = 0.0, sumxx = 0.0, sumy = 0.0, sumxy = 0.0;
							for (int j = 0; j < nread; j++) {
								datacur = &data[j]; bath = datacur->bath; beamflag = datacur->beamflag;
								if (mb_beam_ok(beamflag[i])) {
									nbath++;
									sumx += j; sumxx += j*j;
									sumy += bath[i]; sumxy += j * bath[i];
								}
							}
							if (nbath == pings_read) {
								double variance = 0.0;
								delta = nbath * sumxx - sumx * sumx;
								a = (sumxx * sumy - sumx * sumxy) / delta;
								b = (nbath * sumxy - sumx * sumy) / delta;
								for (int j = 0; j < nread; j++) {
									datacur = &data[j]; bath = datacur->bath; beamflag = datacur->beamflag;
									if (mb_beam_ok(beamflag[i])) { dev = bath[i] - a - b*j; variance += dev*dev; }
								}
								bathmean[i] += sumy; bathvar[i] += variance; nbathvar[i] += nbath;
							}
						}
						for (int i = 0; i < beams_amp; i++) {
							namp = 0; mean = 0.0;
							for (int j = 0; j < nread; j++) {
								datacur = &data[j]; amp = datacur->amp; beamflag = datacur->beamflag;
								if (mb_beam_ok(beamflag[i])) { namp++; mean += amp[i]; }
							}
							if (namp == pings_read) {
								double variance = 0.0; mean /= namp;
								for (int j = 0; j < nread; j++) {
									datacur = &data[j]; amp = datacur->amp;
									if (mb_beam_ok(beamflag[i])) { dev = amp[i] - mean; variance += dev*dev; }
								}
								ampmean[i] += namp * mean; ampvar[i] += variance; nampvar[i] += namp;
							}
						}
						for (int i = 0; i < pixels_ss; i++) {
							nss = 0; mean = 0.0;
							for (int j = 0; j < nread; j++) {
								datacur = &data[j]; ss = datacur->ss;
								if (ss[i] > MB_SIDESCAN_NULL) { nss++; mean += ss[i]; }
							}
							if (nss == pings_read) {
								double variance = 0.0; mean /= nss;
								for (int j = 0; j < nread; j++) {
									datacur = &data[j]; ss = datacur->ss;
									if (ss[i] > MB_SIDESCAN_NULL) { dev = ss[i] - mean; variance += dev*dev; }
								}
								ssmean[i] += nss * mean; ssvar[i] += variance; nssvar[i] += nss;
							}
						}
					}

					if (verbose >= 2) {
						fprintf(stream, "\ndbg2  Processing loop finished in program <%s>\n", THIS_MODULE_NAME);
						fprintf(stream, "dbg2       status:     %d\n", status);
						fprintf(stream, "dbg2       error:      %d\n", error);
						fprintf(stream, "dbg2       nread:      %d\n", nread);
						fprintf(stream, "dbg2       pings_read: %d\n", pings_read);
					}
				}

				timtotfile = (timendpath - timbegfile) / 3600.0;
				if (timtotfile > 0.0) { timtot += timtotfile; spdavgfile = distotfile / timtotfile; }
				if (irecfile <= 0)        mb_notice_log_problem(verbose, mbio_ptr, MB_PROBLEM_NO_DATA);
				else if (timtotfile > 0.0 && spdavgfile >= speed_threshold)
					mb_notice_log_problem(verbose, mbio_ptr, MB_PROBLEM_AVG_TOO_FAST);

				if (print_notices && pass == 0) {
					status = mb_notice_get_list(verbose, mbio_ptr, notice_list);
					for (int i = 0; i < MB_NOTICE_MAX; i++) notice_list_tot[i] += notice_list[i];
				}

				if (pings_read > 2) {
					if (nbathtot_alloc < beams_bath_max) {
						mb_reallocd(verbose, __FILE__, __LINE__, beams_bath_max * sizeof(double), (void **)&bathmeantot, &error);
						mb_reallocd(verbose, __FILE__, __LINE__, beams_bath_max * sizeof(double), (void **)&bathvartot,  &error);
						mb_reallocd(verbose, __FILE__, __LINE__, beams_bath_max * sizeof(int),    (void **)&nbathvartot, &error);
						for (int i = nbathtot_alloc; i < beams_bath_max; i++) { bathmeantot[i] = 0.0; bathvartot[i] = 0.0; nbathvartot[i] = 0; }
						nbathtot_alloc = beams_bath_max;
					}
					if (namptot_alloc < beams_amp_max) {
						mb_reallocd(verbose, __FILE__, __LINE__, beams_amp_max * sizeof(double), (void **)&ampmeantot, &error);
						mb_reallocd(verbose, __FILE__, __LINE__, beams_amp_max * sizeof(double), (void **)&ampvartot,  &error);
						mb_reallocd(verbose, __FILE__, __LINE__, beams_amp_max * sizeof(int),    (void **)&nampvartot, &error);
						for (int i = namptot_alloc; i < beams_amp_max; i++) { ampmeantot[i] = 0.0; ampvartot[i] = 0.0; nampvartot[i] = 0; }
						namptot_alloc = beams_amp_max;
					}
					if (nsstot_alloc < pixels_ss_max) {
						mb_reallocd(verbose, __FILE__, __LINE__, pixels_ss_max * sizeof(double), (void **)&ssmeantot, &error);
						mb_reallocd(verbose, __FILE__, __LINE__, pixels_ss_max * sizeof(double), (void **)&ssvartot,  &error);
						mb_reallocd(verbose, __FILE__, __LINE__, pixels_ss_max * sizeof(int),    (void **)&nssvartot, &error);
						for (int i = nsstot_alloc; i < pixels_ss_max; i++) { ssmeantot[i] = 0.0; ssvartot[i] = 0.0; nssvartot[i] = 0; }
						nsstot_alloc = pixels_ss_max;
					}
					for (int i = 0; i < beams_bath; i++) { bathmeantot[i] += bathmean[i]; bathvartot[i] += bathvar[i]; nbathvartot[i] += nbathvar[i]; }
					for (int i = 0; i < beams_amp; i++)  { ampmeantot[i]  += ampmean[i];  ampvartot[i]  += ampvar[i];  nampvartot[i]  += nampvar[i];  }
					for (int i = 0; i < pixels_ss; i++)  { ssmeantot[i]   += ssmean[i];   ssvartot[i]   += ssvar[i];   nssvartot[i]   += nssvar[i];   }
				}

				status &= mb_close(verbose, &mbio_ptr, &error);

				if (read_datalist)
					read_data = (mb_datalist_read(verbose, datalist, path, dpath, &format, &file_weight, &error) == MB_SUCCESS);
				else
					read_data = false;
			}
			if (read_datalist) mb_datalist_close(verbose, &datalist, &error);

			if (pass > 0 || !coverage_mask || (coverage_mask && coverage_mask_bounds)) done = true;
			pass++;
		}
	}
	else {
		struct mb_info_struct mb_info;
		status = mb_get_info_datalist(verbose, read_file, &format, &mb_info, lonflip_use, &error);
		if (status == MB_SUCCESS) {
			irec = mb_info.nrecords;
			notice_list_tot[MB_DATA_SIDESCAN2]            = mb_info.nrecords_ss1;
			notice_list_tot[MB_DATA_SIDESCAN3]            = mb_info.nrecords_ss2;
			notice_list_tot[MB_DATA_SUBBOTTOM_SUBBOTTOM]  = mb_info.nrecords_sbp;
			notice_list_tot[MB_DATA_SUBBOTTOM_MCS]        = 0;
			notice_list_tot[MB_DATA_SUBBOTTOM_CNTRBEAM]   = 0;
			notice_list_tot[MB_DATA_WATER_COLUMN]         = 0;
			beams_bath_max = mb_info.nbeams_bath;
			ntdbeams = mb_info.nbeams_bath_total;
			ngdbeams = mb_info.nbeams_bath_good;
			nzdbeams = mb_info.nbeams_bath_zero;
			nfdbeams = mb_info.nbeams_bath_flagged;
			beams_amp_max = mb_info.nbeams_amp;
			ntabeams = mb_info.nbeams_amp_total;
			ngabeams = mb_info.nbeams_amp_good;
			nzabeams = mb_info.nbeams_amp_zero;
			nfabeams = mb_info.nbeams_amp_flagged;
			pixels_ss_max = mb_info.npixels_ss;
			ntsbeams = mb_info.npixels_ss_total;
			ngsbeams = mb_info.npixels_ss_good;
			nzsbeams = mb_info.npixels_ss_zero;
			nfsbeams = mb_info.npixels_ss_flagged;
			timtot = mb_info.time_total; distot = mb_info.dist_total; spdavg = mb_info.speed_avg;
			timbeg = mb_info.time_start; mb_get_date(verbose, timbeg, timbeg_i);
			lonbeg = mb_info.lon_start; latbeg = mb_info.lat_start; bathbeg = mb_info.depth_start;
			hdgbeg = mb_info.heading_start; spdbeg = mb_info.speed_start;
			sdpbeg = mb_info.sensordepth_start; altbeg = mb_info.sonaraltitude_start;
			timend = mb_info.time_end; mb_get_date(verbose, timend, timend_i);
			lonend = mb_info.lon_end; latend = mb_info.lat_end; bathend = mb_info.depth_end;
			hdgend = mb_info.heading_end; spdend = mb_info.speed_end;
			sdpend = mb_info.sensordepth_end; altend = mb_info.sonaraltitude_end;
			lonmin = mb_info.lon_min; lonmax = mb_info.lon_max;
			latmin = mb_info.lat_min; latmax = mb_info.lat_max;
			sdpmin = mb_info.sensordepth_min; sdpmax = mb_info.sensordepth_max;
			altmin = mb_info.altitude_min; altmax = mb_info.altitude_max;
			bathmin = mb_info.depth_min; bathmax = mb_info.depth_max;
			ampmin = mb_info.amp_min; ampmax = mb_info.amp_max;
			ssmin = mb_info.ss_min; ssmax = mb_info.ss_max;
			notice_list_tot[MB_PROBLEM_NO_DATA      + MB_DATA_KINDS - (MB_ERROR_MIN)] = mb_info.problem_nodata;
			notice_list_tot[MB_PROBLEM_ZERO_NAV     + MB_DATA_KINDS - (MB_ERROR_MIN)] = mb_info.problem_zeronav;
			notice_list_tot[MB_PROBLEM_TOO_FAST     + MB_DATA_KINDS - (MB_ERROR_MIN)] = mb_info.problem_toofast;
			notice_list_tot[MB_PROBLEM_AVG_TOO_FAST + MB_DATA_KINDS - (MB_ERROR_MIN)] = mb_info.problem_avgtoofast;
			notice_list_tot[MB_PROBLEM_TOO_DEEP     + MB_DATA_KINDS - (MB_ERROR_MIN)] = mb_info.problem_toodeep;
			notice_list_tot[MB_PROBLEM_BAD_DATAGRAM + MB_DATA_KINDS - (MB_ERROR_MIN)] = mb_info.problem_baddatagram;
		}
	}

	if (pings_read > 2) {
		for (int i = 0; i < nbathtot_alloc; i++)
			if (nbathvartot[i] > 0) { bathmeantot[i] /= nbathvartot[i]; bathvartot[i] /= nbathvartot[i]; }
		for (int i = 0; i < namptot_alloc; i++)
			if (nampvartot[i] > 0) { ampmeantot[i] /= nampvartot[i]; ampvartot[i] /= nampvartot[i]; }
		for (int i = 0; i < nsstot_alloc; i++)
			if (nssvartot[i] > 0) { ssmeantot[i] /= nssvartot[i]; ssvartot[i] /= nssvartot[i]; }
	}

	double ngd_percent = ntdbeams > 0 ? 100.0 * ngdbeams / ntdbeams : 0.0;
	double nzd_percent = ntdbeams > 0 ? 100.0 * nzdbeams / ntdbeams : 0.0;
	double nfd_percent = ntdbeams > 0 ? 100.0 * nfdbeams / ntdbeams : 0.0;
	double nga_percent = ntabeams > 0 ? 100.0 * ngabeams / ntabeams : 0.0;
	double nza_percent = ntabeams > 0 ? 100.0 * nzabeams / ntabeams : 0.0;
	double nfa_percent = ntabeams > 0 ? 100.0 * nfabeams / ntabeams : 0.0;
	double ngs_percent = ntsbeams > 0 ? 100.0 * ngsbeams / ntsbeams : 0.0;
	double nzs_percent = ntsbeams > 0 ? 100.0 * nzsbeams / ntsbeams : 0.0;
	double nfs_percent = ntsbeams > 0 ? 100.0 * nfsbeams / ntsbeams : 0.0;

	if (!quick) timtot = (timend - timbeg) / 3600.0;
	if (timtot > 0.0) spdavg = distot / timtot;
	mb_get_jtime(verbose, timbeg_i, timbeg_j);
	mb_get_jtime(verbose, timend_i, timend_j);

	switch (output_format) {
	case FREE_TEXT:
		mb_gmt_text_put(output,"\nData Totals:\nNumber of Records:                    %8d\n", irec);
		isbtmrec = notice_list_tot[MB_DATA_SUBBOTTOM_MCS] + notice_list_tot[MB_DATA_SUBBOTTOM_CNTRBEAM] +
		           notice_list_tot[MB_DATA_SUBBOTTOM_SUBBOTTOM];
		if (isbtmrec > 0) mb_gmt_text_put(output,"Number of Subbottom Records:          %8d\n", isbtmrec);
		if (notice_list_tot[MB_DATA_SIDESCAN2] > 0) mb_gmt_text_put(output,"Number of Secondary Sidescan Records: %8d\n", notice_list_tot[MB_DATA_SIDESCAN2]);
		if (notice_list_tot[MB_DATA_SIDESCAN3] > 0) mb_gmt_text_put(output,"Number of Tertiary Sidescan Records:  %8d\n", notice_list_tot[MB_DATA_SIDESCAN3]);
		if (notice_list_tot[MB_DATA_WATER_COLUMN] > 0) mb_gmt_text_put(output,"Number of Water Column Records:       %8d\n", notice_list_tot[MB_DATA_WATER_COLUMN]);
		mb_gmt_text_put(output,"Bathymetry Data (%d beams):\n", beams_bath_max);
		mb_gmt_text_put(output,"  Number of Beams:         %8d\n", ntdbeams);
		mb_gmt_text_put(output,"  Number of Good Beams:    %8d     %5.2f%%\n", ngdbeams, ngd_percent);
		mb_gmt_text_put(output,"  Number of Zero Beams:    %8d     %5.2f%%\n", nzdbeams, nzd_percent);
		mb_gmt_text_put(output,"  Number of Flagged Beams: %8d     %5.2f%%\n", nfdbeams, nfd_percent);
		mb_gmt_text_put(output,"Amplitude Data (%d beams):\n", beams_amp_max);
		mb_gmt_text_put(output,"  Number of Beams:         %8d\n", ntabeams);
		mb_gmt_text_put(output,"  Number of Good Beams:    %8d     %5.2f%%\n", ngabeams, nga_percent);
		mb_gmt_text_put(output,"  Number of Zero Beams:    %8d     %5.2f%%\n", nzabeams, nza_percent);
		mb_gmt_text_put(output,"  Number of Flagged Beams: %8d     %5.2f%%\n", nfabeams, nfa_percent);
		mb_gmt_text_put(output,"Sidescan Data (%d pixels):\n", pixels_ss_max);
		mb_gmt_text_put(output,"  Number of Pixels:        %8d\n", ntsbeams);
		mb_gmt_text_put(output,"  Number of Good Pixels:   %8d     %5.2f%%\n", ngsbeams, ngs_percent);
		mb_gmt_text_put(output,"  Number of Zero Pixels:   %8d     %5.2f%%\n", nzsbeams, nzs_percent);
		mb_gmt_text_put(output,"  Number of Flagged Pixels:%8d     %5.2f%%\n", nfsbeams, nfs_percent);
		mb_gmt_text_put(output,"\nNavigation Totals:\nTotal Time:         %10.4f hours\n", timtot);
		mb_gmt_text_put(output,"Total Track Length: %10.4f km\n", distot);
		mb_gmt_text_put(output,"Average Speed:      %10.4f km/hr (%7.4f knots)\n", spdavg, spdavg / 1.85);
		mb_gmt_text_put(output,"\nStart of Data:\nTime:  %2.2d %2.2d %4.4d %2.2d:%2.2d:%2.2d.%6.6d  JD%d (%4.4d-%2.2d-%2.2dT%2.2d:%2.2d:%2.2d.%6.6d)\n",
		        timbeg_i[1], timbeg_i[2], timbeg_i[0], timbeg_i[3], timbeg_i[4], timbeg_i[5], timbeg_i[6], timbeg_j[1],
		        timbeg_i[0], timbeg_i[1], timbeg_i[2], timbeg_i[3], timbeg_i[4], timbeg_i[5], timbeg_i[6]);
		if (bathy_in_meters) mb_gmt_text_put(output,"Lon: %15.9f     Lat: %15.9f     Depth: %10.4f meters\n", lonbeg, latbeg, bathbeg);
		else                 mb_gmt_text_put(output,"Lon: %15.9f     Lat: %15.9f     Depth: %10.4f feet\n",   lonbeg, latbeg, bathy_scale * bathbeg);
		mb_gmt_text_put(output,"Speed: %7.4f km/hr (%7.4f knots)  Heading:%9.4f degrees\n", spdbeg, spdbeg/1.85, hdgbeg);
		mb_gmt_text_put(output,"Sonar Depth:%10.4f m  Sonar Altitude:%10.4f m\n", sdpbeg, altbeg);
		mb_gmt_text_put(output,"\nEnd of Data:\nTime:  %2.2d %2.2d %4.4d %2.2d:%2.2d:%2.2d.%6.6d  JD%d (%4.4d-%2.2d-%2.2dT%2.2d:%2.2d:%2.2d.%6.6d)\n",
		        timend_i[1], timend_i[2], timend_i[0], timend_i[3], timend_i[4], timend_i[5], timend_i[6], timend_j[1],
		        timend_i[0], timend_i[1], timend_i[2], timend_i[3], timend_i[4], timend_i[5], timend_i[6]);
		if (bathy_in_meters) mb_gmt_text_put(output,"Lon: %15.9f     Lat: %15.9f     Depth: %10.4f meters\n", lonend, latend, bathend);
		else                 mb_gmt_text_put(output,"Lon: %15.9f     Lat: %15.9f     Depth: %10.4f feet\n",   lonend, latend, bathy_scale * bathend);
		mb_gmt_text_put(output,"Speed: %7.4f km/hr (%7.4f knots)  Heading:%9.4f degrees\n", spdend, spdend/1.85, hdgend);
		mb_gmt_text_put(output,"Sonar Depth:%10.4f m  Sonar Altitude:%10.4f m\n", sdpend, altend);
		mb_gmt_text_put(output,"\nLimits:\nMinimum Longitude:   %15.9f   Maximum Longitude:   %15.9f\n", lonmin, lonmax);
		mb_gmt_text_put(output,"Minimum Latitude:    %15.9f   Maximum Latitude:    %15.9f\n", latmin, latmax);
		mb_gmt_text_put(output,"Minimum Sonar Depth: %10.4f   Maximum Sonar Depth: %10.4f\n", sdpmin, sdpmax);
		mb_gmt_text_put(output,"Minimum Altitude:    %10.4f   Maximum Altitude:    %10.4f\n", altmin, altmax);
		if (ngdbeams > 0 || verbose >= 1) mb_gmt_text_put(output,"Minimum Depth:       %10.4f   Maximum Depth:       %10.4f\n", bathy_scale * bathmin, bathy_scale * bathmax);
		if (ngabeams > 0 || verbose >= 1) mb_gmt_text_put(output,"Minimum Amplitude:   %10.4f   Maximum Amplitude:   %10.4f\n", ampmin, ampmax);
		if (ngsbeams > 0 || verbose >= 1) mb_gmt_text_put(output,"Minimum Sidescan:    %10.4f   Maximum Sidescan:    %10.4f\n", ssmin, ssmax);
		break;
	case JSON:
		mb_gmt_text_put(output,"\"data_totals\": {\n\"number_of_records\": \"%d\"", irec);
		isbtmrec = notice_list_tot[MB_DATA_SUBBOTTOM_MCS] + notice_list_tot[MB_DATA_SUBBOTTOM_CNTRBEAM] +
		           notice_list_tot[MB_DATA_SUBBOTTOM_SUBBOTTOM];
		if (isbtmrec > 0) mb_gmt_text_put(output,",\n\"number_of_subbottom_records\":\"%d\"\n", isbtmrec);
		if (notice_list_tot[MB_DATA_SIDESCAN2] > 0) mb_gmt_text_put(output,",\n\"number_of_secondary_sidescan_records\": \"%d\"", notice_list_tot[MB_DATA_SIDESCAN2]);
		if (notice_list_tot[MB_DATA_SIDESCAN3] > 0) mb_gmt_text_put(output,",\n\"number_of_tertiary_sidescan_records\": \"%d\"", notice_list_tot[MB_DATA_SIDESCAN3]);
		if (notice_list_tot[MB_DATA_WATER_COLUMN] > 0) mb_gmt_text_put(output,",\n\"number_of_water_column_records\": \"%d\"", notice_list_tot[MB_DATA_WATER_COLUMN]);
		mb_gmt_text_put(output,"\n},\n");
		mb_gmt_text_put(output,"\"bathymetry_data\": {\n\"max_beams_per_ping\": \"%d\",\n\"number_beams\": \"%d\",\n", beams_bath_max, ntdbeams);
		mb_gmt_text_put(output,"\"number_good_beams\": \"%d\",\n\"percent_good_beams\": \"%5.2f\",\n", ngdbeams, ngd_percent);
		mb_gmt_text_put(output,"\"number_zero_beams\": \"%d\",\n\"percent_zero_beams\": \"%5.2f\",\n", nzdbeams, nzd_percent);
		mb_gmt_text_put(output,"\"number_flagged_beams\": \"%d\",\n\"percent_flagged_beams\": \"%5.2f\"\n},\n", nfdbeams, nfd_percent);
		mb_gmt_text_put(output,"\"amplitude_data\": {\n\"max_beams_per_ping\": \"%d\",\n\"number_beams\": \"%d\",\n", beams_amp_max, ntabeams);
		mb_gmt_text_put(output,"\"number_good_beams\": \"%d\",\n\"percent_good_beams\": \" %5.2f\",\n", ngabeams, nga_percent);
		mb_gmt_text_put(output,"\"number_zero_beams\": \"%d\",\n\"percent_zero_beams\": \"%5.2f\",\n", nzabeams, nza_percent);
		mb_gmt_text_put(output,"\"number_flagged_beams\": \"%d\",\n\"percent_flagged_beams\": \"%5.2f\"\n},\n", nfabeams, nfa_percent);
		mb_gmt_text_put(output,"\"sidescan_data\": {\n\"max_pixels_per_ping\": \"%d\",\n\"number_of_pixels\": \"%d\",\n", pixels_ss_max, ntsbeams);
		mb_gmt_text_put(output,"\"number_good_pixels\": \"%d\",\n\"percent_good_pixels\": \"%5.2f\",\n", ngsbeams, ngs_percent);
		mb_gmt_text_put(output,"\"number_zero_pixels\": \"%d\",\n\"percent_zero_pixels\": \"%5.2f\",\n", nzsbeams, nzs_percent);
		mb_gmt_text_put(output,"\"number_flagged_pixels\": \"%d\",\n\"percent_flagged_pixels\": \"%5.2f\"\n},\n", nfsbeams, nfs_percent);
		mb_gmt_text_put(output,"\"navigation_totals\": {\n\"total_time_hours\": \"%.4f\",\n\"total_track_length_km\": \"%.4f\",\n", timtot, distot);
		mb_gmt_text_put(output,"\"average_speed_km_per_hr\": \"%.4f\",\n\"average_speed_knots\": \"%.4f\"\n},\n", spdavg, spdavg / 1.85);
		mb_gmt_text_put(output,"\"start_of_data\": {\n\"time\": \"%2.2d %2.2d %4.4d %2.2d:%2.2d:%2.2d.%6.6d  JD%d\",\n", timbeg_i[1], timbeg_i[2], timbeg_i[0], timbeg_i[3], timbeg_i[4], timbeg_i[5], timbeg_i[6], timbeg_j[1]);
		mb_gmt_text_put(output,"\"time_iso\": \"%4.4d-%2.2d-%2.2dT%2.2d:%2.2d:%2.2d.%6.6d\",\n", timbeg_i[0], timbeg_i[1], timbeg_i[2], timbeg_i[3], timbeg_i[4], timbeg_i[5], timbeg_i[6]);
		if (bathy_in_meters) mb_gmt_text_put(output,"\"longitude\": \"%.9f\",\n\"latitude\": \"%.9f\",\n\"depth_meters\": \"%.4f\",\n", lonbeg, latbeg, bathbeg);
		else                 mb_gmt_text_put(output,"\"longitude\": \"%.9f\",\n\"latitude\": \"%.9f\",\n\"depth_feet\": \"%.4f\",\n",   lonbeg, latbeg, bathy_scale * bathbeg);
		mb_gmt_text_put(output,"\"speed_km_per_hour\": \"%.4f\",\n\"speed_knots\": \"%.4f\",\n\"heading_degrees\": \"%.4f\",\n", spdbeg, spdbeg/1.85, hdgbeg);
		mb_gmt_text_put(output,"\"sonar_depth_meters\": \"%.4f\",\n\"sonar_altitude_meters\": \"%.4f\"\n},\n", sdpbeg, altbeg);
		mb_gmt_text_put(output,"\"end_of_data\": {\n\"time\": \"%2.2d %2.2d %4.4d %2.2d:%2.2d:%2.2d.%6.6d  JD%d\",\n", timend_i[1], timend_i[2], timend_i[0], timend_i[3], timend_i[4], timend_i[5], timend_i[6], timend_j[1]);
		mb_gmt_text_put(output,"\"time_iso\": \"%4.4d-%2.2d-%2.2dT%2.2d:%2.2d:%2.2d.%6.6d\",\n", timend_i[0], timend_i[1], timend_i[2], timend_i[3], timend_i[4], timend_i[5], timend_i[6]);
		if (bathy_in_meters) mb_gmt_text_put(output,"\"longitude\": \"%.9f\",\n\"latitude\": \"%.9f\",\n\"depth_meters\": \"%.4f\",\n", lonend, latend, bathend);
		else                 mb_gmt_text_put(output,"\"longitude\": \"%.9f\",\n\"latitude\": \"%.9f\",\n\"depth_feet\": \"%.4f\",\n",   lonend, latend, bathy_scale * bathend);
		mb_gmt_text_put(output,"\"speed_km_per_hour\": \"%.4f\",\n\"speed_knots\": \"%.4f\",\n\"heading_degrees\": \"%.4f\",\n", spdend, spdend/1.85, hdgend);
		mb_gmt_text_put(output,"\"sonar_depth_meters\": \"%.4f\",\n\"sonar_altitude_meters\": \"%.4f\"\n},\n", sdpend, altend);
		mb_gmt_text_put(output,"\"limits\": {\n\"minimum_longitude\": \"%.9f\",\n\"maximum_longitude\": \"%.9f\",\n", lonmin, lonmax);
		mb_gmt_text_put(output,"\"minimum_latitude\": \"%.9f\",\n\"maximum_latitude\": \"%.9f\",\n", latmin, latmax);
		mb_gmt_text_put(output,"\"minimum_sonar_depth\": \"%.4f\",\n\"maximum_sonar_depth\": \"%.4f\",\n", sdpmin, sdpmax);
		mb_gmt_text_put(output,"\"minimum_altitude\": \"%.4f\",\n\"maximum_altitude\": \"%.4f\"", altmin, altmax);
		if (ngdbeams > 0 || verbose >= 1) mb_gmt_text_put(output,",\n\"minimum_depth\": \"%.4f\",\n\"maximum_depth\": \"%.4f\"", bathy_scale * bathmin, bathy_scale * bathmax);
		if (ngabeams > 0 || verbose >= 1) mb_gmt_text_put(output,",\n\"minimum_amplitude\": \"%.4f\",\n\"maximum_amplitude\": \"%.4f\"", ampmin, ampmax);
		if (ngsbeams > 0 || verbose >= 1) mb_gmt_text_put(output,",\n\"minimum_sidescan\": \"%.4f\",\n\"maximum_sidescan\": \"%.4f\"", ssmin, ssmax);
		mb_gmt_text_put(output,"\n}");
		break;
	case XML:
		mb_gmt_text_put(output,"\t<data_totals>\n\t\t<number_of_records>%d</number_of_records>\n", irec);
		isbtmrec = notice_list_tot[MB_DATA_SUBBOTTOM_MCS] + notice_list_tot[MB_DATA_SUBBOTTOM_CNTRBEAM] +
		           notice_list_tot[MB_DATA_SUBBOTTOM_SUBBOTTOM];
		if (isbtmrec > 0) mb_gmt_text_put(output,"\t\t<number_of_subbottom_records>%d</number_of_subbottom_records>\n", isbtmrec);
		if (notice_list_tot[MB_DATA_SIDESCAN2] > 0) mb_gmt_text_put(output,"\t\t<number_of_secondary_sidescan_records>%d</number_of_secondary_sidescan_records>\n", notice_list_tot[MB_DATA_SIDESCAN2]);
		if (notice_list_tot[MB_DATA_SIDESCAN3] > 0) mb_gmt_text_put(output,"\t\t<number_of_tertiary_sidescan_records>%d</number_of_tertiary_sidescan_records>\n", notice_list_tot[MB_DATA_SIDESCAN3]);
		if (notice_list_tot[MB_DATA_WATER_COLUMN] > 0) mb_gmt_text_put(output,"\t\t<number_of_water_column_records>%d</number_of_water_column_records>\n", notice_list_tot[MB_DATA_WATER_COLUMN]);
		mb_gmt_text_put(output,"\t</data_totals>\n");
		mb_gmt_text_put(output,"\t<bathymetry_data>\n\t\t<max_beams_per_ping>%d</max_beams_per_ping>\n\t\t<number_beams>%d</number_beams>\n", beams_bath_max, ntdbeams);
		mb_gmt_text_put(output,"\t\t<number_good_beams>%d</number_good_beams>\n\t\t<percent_good_beams>%.2f</percent_good_beams>\n", ngdbeams, ngd_percent);
		mb_gmt_text_put(output,"\t\t<number_zero_beams>%d</number_zero_beams>\n\t\t<percent_zero_beams>%.2f</percent_zero_beams>\n", nzdbeams, nzd_percent);
		mb_gmt_text_put(output,"\t\t<number_flagged_beams>%d</number_flagged_beams>\n\t\t<percent_flagged_beams>%.2f</percent_flagged_beams>\n\t</bathymetry_data>\n", nfdbeams, nfd_percent);
		mb_gmt_text_put(output,"\t<amplitude_data>\n\t\t<max_beams_per_ping>%d</max_beams_per_ping>\n\t\t<number_beams>%d</number_beams>\n", beams_bath_max, ntabeams);
		mb_gmt_text_put(output,"\t\t<number_good_beams>%d</number_good_beams>\n\t\t<percent_good_beams>%.2f</percent_good_beams>\n", ngabeams, nga_percent);
		mb_gmt_text_put(output,"\t\t<number_zero_beams>%d</number_zero_beams>\n\t\t<percent_zero_beams>%.2f</percent_zero_beams>\n", nzabeams, nza_percent);
		mb_gmt_text_put(output,"\t\t<number_flagged_beams>%d</number_flagged_beams>\n\t\t<percent_flagged_beams>%.2f</percent_flagged_beams>\n\t</amplitude_data>\n", nfabeams, nfa_percent);
		mb_gmt_text_put(output,"\t<sidescan_data>\n\t\t<max_pixels_per_ping>%d</max_pixels_per_ping>\n\t\t<number_pixels>%d</number_pixels>\n", pixels_ss_max, ntsbeams);
		mb_gmt_text_put(output,"\t\t<number_good_pixels>%d</number_good_pixels>\n\t\t<percent_good_pixels>%.2f</percent_good_pixels>\n", ngsbeams, ngs_percent);
		mb_gmt_text_put(output,"\t\t<number_zero_pixels>%d</number_zero_pixels>\n\t\t<percent_zero_pixels>%.2f</percent_zero_pixels>\n", nzsbeams, nzs_percent);
		mb_gmt_text_put(output,"\t\t<number_flagged_pixels>%d</number_flagged_pixels>\n\t\t<percent_flagged_pixels>%.2f</percent_flagged_pixels>\n\t</sidescan_data>\n", nfsbeams, nfs_percent);
		mb_gmt_text_put(output,"\t<tnavigation_totals>\n\t\t<total_time_hours>%.4f</total_time_hours>\n", timtot);
		mb_gmt_text_put(output,"\t\t<total_track_length_km>%.4f</total_track_length_km>\n", distot);
		mb_gmt_text_put(output,"\t\t<average_speed_km_per_hr>%.4f</average_speed_km_per_hr>\n", spdavg);
		mb_gmt_text_put(output,"\t\t<average_speed_knots>%.4f</average_speed_knots>\n\t</tnavigation_totals>\n", spdavg / 1.85);
		mb_gmt_text_put(output,"\t<start_of_data>\n\t\t<time>%2.2d %2.2d %4.4d %2.2d:%2.2d:%2.2d.%6.6d  JD%d</time>\n", timbeg_i[1], timbeg_i[2], timbeg_i[0], timbeg_i[3], timbeg_i[4], timbeg_i[5], timbeg_i[6], timbeg_j[1]);
		mb_gmt_text_put(output,"\t\t<time_iso>%4.4d-%2.2d-%2.2dT%2.2d:%2.2d:%2.2d.%6.6d</time_iso>\n", timbeg_i[0], timbeg_i[1], timbeg_i[2], timbeg_i[3], timbeg_i[4], timbeg_i[5], timbeg_i[6]);
		mb_gmt_text_put(output,"\t\t<longitude>%.9f</longitude>\n\t\t<latitude>%.9f</latitude>\n", lonbeg, latbeg);
		mb_gmt_text_put(output,"\t\t<depth_meters>%.4f</depth_meters>\n", bathy_in_meters ? bathbeg : bathy_scale * bathbeg);
		mb_gmt_text_put(output,"\t\t<speed_km_per_hour>%.4f</speed_km_per_hour>\n\t\t<speed_knots>%.4f</speed_knots>\n", spdbeg, spdbeg/1.85);
		mb_gmt_text_put(output,"\t\t<heading_degrees>%.4f</heading_degrees>\n", hdgbeg);
		mb_gmt_text_put(output,"\t\t<sonar_depth_meters>%.4f</sonar_depth_meters>\n\t\t<sonar_altitude_meters>%.4f</sonar_altitude_meters>\n\t</start_of_data>\n", sdpbeg, altbeg);
		mb_gmt_text_put(output,"\t<end_of_data>\n\t\t<time>%2.2d %2.2d %4.4d %2.2d:%2.2d:%2.2d.%6.6d  JD%d</time>\n", timend_i[1], timend_i[2], timend_i[0], timend_i[3], timend_i[4], timend_i[5], timend_i[6], timend_j[1]);
		mb_gmt_text_put(output,"\t\t<time_iso>%4.4d-%2.2d-%2.2dT%2.2d:%2.2d:%2.2d.%6.6d</time_iso>\n", timend_i[0], timend_i[1], timend_i[2], timend_i[3], timend_i[4], timend_i[5], timend_i[6]);
		mb_gmt_text_put(output,"\t\t<longitude>%.9f</longitude>\n\t\t<latitude>%.9f</latitude>\n", lonend, latend);
		mb_gmt_text_put(output,"\t\t<depth_meters>%.4f</depth_meters>\n", bathy_in_meters ? bathend : bathy_scale * bathend);
		mb_gmt_text_put(output,"\t\t<speed_km_per_hour>%.4f</speed_km_per_hour>\n\t\t<speed_knots>%.4f</speed_knots>\n", spdend, spdend/1.85);
		mb_gmt_text_put(output,"\t\t<heading_degrees>%.4f</heading_degrees>\n", hdgend);
		mb_gmt_text_put(output,"\t\t<sonar_depth_meters>%.4f</sonar_depth_meters>\n\t\t<sonar_altitude_meters>%.4f</sonar_altitude_meters>\n\t</end_of_data>\n", sdpend, altend);
		mb_gmt_text_put(output,"\t<limits>\n\t\t<minimum_longitude>%.9f</minimum_longitude>\n\t\t<maximum_longitude>%.9f</maximum_longitude>\n", lonmin, lonmax);
		mb_gmt_text_put(output,"\t\t<minimum_latitude>%.9f</minimum_latitude>\n\t\t<maximum_latitude>%.9f</maximum_latitude>\n", latmin, latmax);
		mb_gmt_text_put(output,"\t\t<minimum_sonar_depth>%.4f</minimum_sonar_depth>\n\t\t<maximum_sonar_depth>%.4f</maximum_sonar_depth>\n", sdpmin, sdpmax);
		mb_gmt_text_put(output,"\t\t<minimum_altitude>%.4f</minimum_altitude>\n\t\t<maximum_altitude>%.4f</maximum_altitude>\n", altmin, altmax);
		if (ngdbeams > 0 || verbose >= 1) { mb_gmt_text_put(output,"\t\t<minimum_depth>%.4f</minimum_depth>\n\t\t<maximum_depth>%.4f</maximum_depth>\n", bathy_scale * bathmin, bathy_scale * bathmax); }
		if (ngabeams > 0 || verbose >= 1) { mb_gmt_text_put(output,"\t\t<minimum_amplitude>%.4f</minimum_amplitude>\n\t\t<maximum_amplitude>%.4f</maximum_amplitude>\n", ampmin, ampmax); }
		if (ngsbeams > 0 || verbose >= 1) { mb_gmt_text_put(output,"\t\t<minimum_sidescan>%.4f</minimum_sidescan>\n\t\t<maximum_sidescan>%.4f</maximum_sidescan>\n", ssmin, ssmax); }
		mb_gmt_text_put(output,"\t</limits>\n");
		break;
	default: break;
	}

	if (pings_read > 2 && beams_bath_max > 0 && (ngdbeams > 0 || verbose >= 1)) {
		switch (output_format) {
		case FREE_TEXT:
			mb_gmt_text_put(output,"\nBeam Bathymetry Variances:\nPings Averaged: %d\n", pings_read);
			mb_gmt_text_put(output," Beam     N      Mean     Variance    Sigma\n ----     -      ----     --------    -----\n");
			for (int i = 0; i < beams_bath_max; i++)
				mb_gmt_text_put(output,"%4d  %5d   %8.2f   %8.2f  %8.2f\n", i, nbathvartot[i],
				        bathy_scale * bathmeantot[i],
				        bathy_scale * bathy_scale * bathvartot[i],
				        bathy_scale * sqrt(bathvartot[i]));
			mb_gmt_text_put(output,"\n");
			break;
		case JSON:
			mb_gmt_text_put(output,",\n\"beam_bathymetry_variances\":{\n\"pings_averaged\": \"%d\",\n", pings_read);
			mb_gmt_text_put(output,"\"columns\" : \"#beam,N,mean,variance,sigma\",\n\"values\": [\n");
			for (int i = 0; i < beams_bath_max; i++) {
				if (i > 0) mb_gmt_text_put(output,",\n");
				double sigma = bathy_scale * sqrt(bathvartot[i]);
				if (isnan(sigma)) sigma = 0.0;
				mb_gmt_text_put(output,"{\"row\":\"%d,%d,%.2f,%.2f,%.2f\"}", i, nbathvartot[i],
				        bathy_scale * bathmeantot[i], bathy_scale * bathy_scale * bathvartot[i], sigma);
			}
			mb_gmt_text_put(output,"]}");
			break;
		case XML:
			mb_gmt_text_put(output,"\t<beam_bathymetry_variances>\n\t\t<pings_averaged>%d</pings_averaged>\n", pings_read);
			mb_gmt_text_put(output,"\t\t<columns>pixel,N,mean,variance,sigma</columns>\n\t\t<values>\n");
			for (int i = 0; i < beams_bath_max; i++) {
				double sigma = bathy_scale * sqrt(bathvartot[i]);
				if (isnan(sigma)) sigma = 0.0;
				mb_gmt_text_put(output,"\t\t\t<row>%d,%d,%.2f,%.2f,%.2f</row>\n", i, nbathvartot[i],
				        bathy_scale * bathmeantot[i], bathy_scale * bathy_scale * bathvartot[i], sigma);
			}
			mb_gmt_text_put(output,"\t\t</values>\n\t</beam_bathymetry_variances>\n");
			break;
		default: break;
		}
	}
	if (pings_read > 2 && beams_amp_max > 0 && (ngabeams > 0 || verbose >= 1)) {
		switch (output_format) {
		case FREE_TEXT:
			mb_gmt_text_put(output,"\nBeam Amplitude Variances:\nPings Averaged: %d\n", pings_read);
			mb_gmt_text_put(output," Beam     N      Mean     Variance    Sigma\n ----     -      ----     --------    -----\n");
			for (int i = 0; i < beams_amp_max; i++)
				mb_gmt_text_put(output,"%4d  %5d   %8.2f   %8.2f  %8.2f\n", i, nampvartot[i], ampmeantot[i], ampvartot[i], sqrt(ampvartot[i]));
			mb_gmt_text_put(output,"\n");
			break;
		case JSON:
			mb_gmt_text_put(output,",\n\"beam_amplitude_variances\":{\n\"pings_averaged\": \"%d\",\n", pings_read);
			mb_gmt_text_put(output,"\"columns\":\"beam,N,mean,variance,sigma\",\n\"values\": [\n");
			for (int i = 0; i < beams_amp_max; i++) {
				if (i > 0) mb_gmt_text_put(output,",\n");
				double sigma = sqrt(ampvartot[i]); if (isnan(sigma)) sigma = 0;
				mb_gmt_text_put(output,"{\"row\" : \"%d,%d,%.2f,%.2f,%.2f\"}", i, nampvartot[i], ampmeantot[i], ampvartot[i], sigma);
			}
			mb_gmt_text_put(output,"\n]}");
			break;
		case XML:
			mb_gmt_text_put(output,"\t<beam_amplitude_variances>\n\t\t<pings_averaged>%d</pings_averaged>\n", pings_read);
			mb_gmt_text_put(output,"\t\t<columns>pixel,N,mean,variance,sigma</columns>\n\t\t<values>\n");
			for (int i = 0; i < beams_amp_max; i++) {
				double sigma = sqrt(ampvartot[i]); if (isnan(sigma)) sigma = 0.0;
				mb_gmt_text_put(output,"\t\t\t<row>%d,%d,%.2f,%.2f,%.2f</row>\n", i, nampvartot[i], ampmeantot[i], ampvartot[i], sigma);
			}
			mb_gmt_text_put(output,"\t\t</values>\n\t</beam_amplitude_variances>\n");
			break;
		default: break;
		}
	}
	if (pings_read > 2 && pixels_ss_max > 0 && (ngsbeams > 0 || verbose >= 1)) {
		switch (output_format) {
		case FREE_TEXT:
			mb_gmt_text_put(output,"\nPixel Sidescan Variances:\nPings Averaged: %d\n", pings_read);
			mb_gmt_text_put(output," Beam     N      Mean     Variance    Sigma\n ----     -      ----     --------    -----\n");
			for (int i = 0; i < pixels_ss_max; i++)
				mb_gmt_text_put(output,"%4d  %5d   %8.2f   %8.2f  %8.2f\n", i, nssvartot[i], ssmeantot[i], ssvartot[i], sqrt(ssvartot[i]));
			mb_gmt_text_put(output,"\n");
			break;
		case JSON:
			mb_gmt_text_put(output,",\n\"pixel_sidescan_variances\":{\n\"pings_averaged\": \"%d\",\n", pings_read);
			mb_gmt_text_put(output,"\"columns\":\"pixel,N,mean,variance,sigma\",\n\"values\": [\n");
			for (int i = 0; i < pixels_ss_max; i++) {
				if (i > 0) mb_gmt_text_put(output,",\n");
				double sigma = sqrt(ssvartot[i]); if (isnan(sigma)) sigma = 0.0;
				mb_gmt_text_put(output,"{\"row\":\"%d,%d,%.2f,%.2f,%.2f\"}", i, nssvartot[i], ssmeantot[i], ssvartot[i], sigma);
			}
			mb_gmt_text_put(output,"\n]\n}");
			break;
		case XML:
			mb_gmt_text_put(output,"\t<pixel_sidescan_variances>\n\t\t<pings_averaged>%d</pings_averaged>\n", pings_read);
			mb_gmt_text_put(output,"\t\t<columns>pixel,N,mean,variance,sigma</columns>\n\t\t<values>\n");
			for (int i = 0; i < pixels_ss_max; i++) {
				double sigma = sqrt(ssvartot[i]); if (isnan(sigma)) sigma = 0.0;
				mb_gmt_text_put(output,"\t\t\t<row>%d,%d,%.2f,%.2f,%.2f</row>\n", i, nssvartot[i], ssmeantot[i], ssvartot[i], sigma);
			}
			mb_gmt_text_put(output,"\t\t</values>\n\t</pixel_sidescan_variances>\n");
			break;
		default: break;
		}
	}

	if (print_notices) {
		switch (output_format) {
		case FREE_TEXT:
			mb_gmt_text_put(output,"\nData Record Type Notices:\n");
			for (int i = 0; i <= MB_DATA_KINDS; i++)
				if (notice_list_tot[i] > 0) { char *m; mb_notice_message(verbose, i, &m); mb_gmt_text_put(output,"DN: %d %s\n", notice_list_tot[i], m); }
			mb_gmt_text_put(output,"\nNonfatal Error Notices:\n");
			for (int i = MB_DATA_KINDS + 1; i <= MB_DATA_KINDS - (MB_ERROR_MIN); i++)
				if (notice_list_tot[i] > 0) { char *m; mb_notice_message(verbose, i, &m); mb_gmt_text_put(output,"EN: %d %s\n", notice_list_tot[i], m); }
			mb_gmt_text_put(output,"\nProblem Notices:\n");
			for (int i = MB_DATA_KINDS - (MB_ERROR_MIN) + 1; i < MB_NOTICE_MAX; i++)
				if (notice_list_tot[i] > 0) { char *m; mb_notice_message(verbose, i, &m); mb_gmt_text_put(output,"PN: %d %s\n", notice_list_tot[i], m); }
			break;
		case JSON: {
			mb_gmt_text_put(output,",\n\"notices\": {\n\"data_record_type_notices\": [\n");
			int notice_total = 0;
			for (int i = 0; i <= MB_DATA_KINDS; i++)
				if (notice_list_tot[i] > 0) {
					char *m; mb_notice_message(verbose, i, &m);
					if (notice_total > 0) mb_gmt_text_put(output,",\n");
					mb_gmt_text_put(output,"{\"notice\": {\n\"notice_number\": \"%d\",\n\"notice_message\": \"%s\"\n}}", notice_list_tot[i], m);
					notice_total++;
				}
			if (notice_total > 0) mb_gmt_text_put(output,"\n");
			mb_gmt_text_put(output,"]");
			notice_total = 0;
			mb_gmt_text_put(output,",\n\"nonfatal_error_notices\": [\n");
			for (int i = MB_DATA_KINDS + 1; i <= MB_DATA_KINDS - (MB_ERROR_MIN); i++)
				if (notice_list_tot[i] > 0) {
					char *m; mb_notice_message(verbose, i, &m);
					if (notice_total > 0) mb_gmt_text_put(output,",\n");
					mb_gmt_text_put(output,"{\"notice\": {\n\"notice_number\": \"%d\",\n\"notice_message\": \"%s\"\n}}", notice_list_tot[i], m);
					notice_total++;
				}
			if (notice_total > 0) mb_gmt_text_put(output,"\n");
			mb_gmt_text_put(output,"]");
			notice_total = 0;
			mb_gmt_text_put(output,",\n\"problem_notices\": [\n");
			for (int i = MB_DATA_KINDS - (MB_ERROR_MIN) + 1; i < MB_NOTICE_MAX; i++)
				if (notice_list_tot[i] > 0) {
					char *m; mb_notice_message(verbose, i, &m);
					if (notice_total > 0) mb_gmt_text_put(output,",\n");
					mb_gmt_text_put(output,"{\"notice\": {\n\"notice_number\": \"%d\",\n\"notice_message\": \"%s\"\n}}", notice_list_tot[i], m);
					notice_total++;
				}
			if (notice_total > 0) mb_gmt_text_put(output,"\n");
			mb_gmt_text_put(output,"]\n}");
			break;
		}
		case XML:
			mb_gmt_text_put(output,"\t<data_record_type_notices>\n");
			for (int i = 0; i <= MB_DATA_KINDS; i++)
				if (notice_list_tot[i] > 0) {
					char *m; mb_notice_message(verbose, i, &m);
					mb_gmt_text_put(output,"\t\t<notice_number>%d</notice_number>\n\t\t<notice_messsage>%s</notice_messsage>\n", notice_list_tot[i], m);
				}
			mb_gmt_text_put(output,"\t</data_record_type_notices>\n\t<nonfatal_error_notices>\n");
			for (int i = MB_DATA_KINDS + 1; i <= MB_DATA_KINDS - (MB_ERROR_MIN); i++)
				if (notice_list_tot[i] > 0) {
					char *m; mb_notice_message(verbose, i, &m);
					mb_gmt_text_put(output,"\t\t<notice_number>%d</notice_number>\n\t\t<notice_messsage>%s</notice_messsage>\n", notice_list_tot[i], m);
				}
			mb_gmt_text_put(output,"\t</nonfatal_error_notices>\n\t<problem_notices>\n");
			for (int i = MB_DATA_KINDS - (MB_ERROR_MIN) + 1; i < MB_NOTICE_MAX; i++)
				if (notice_list_tot[i] > 0) {
					char *m; mb_notice_message(verbose, i, &m);
					mb_gmt_text_put(output,"\t\t<notice_number>%d</notice_number>\n\t\t<notice_messsage>%s</notice_messsage>\n", notice_list_tot[i], m);
				}
			mb_gmt_text_put(output,"\t</problem_notices>\n");
			break;
		default: break;
		}
	}

	if (coverage_mask) {
		switch (output_format) {
		case FREE_TEXT:
			mb_gmt_text_put(output,"\nCoverage Mask:\nCM dimensions: %d %d\n", mask_nx, mask_ny);
			for (int j = mask_ny - 1; j >= 0; j--) {
				mb_gmt_text_put(output,"CM:  ");
				for (int i = 0; i < mask_nx; i++) mb_gmt_text_put(output," %1d", mask[i + j * mask_nx]);
				mb_gmt_text_put(output,"\n");
			}
			break;
		case JSON:
			mb_gmt_text_put(output,",\n\"coverage_mask\": {\n\"dimensions_nx\": \"%d\",\n\"dimensions_ny\": \"%d\",\n\"mask\": \" ", mask_nx, mask_ny);
			for (int j = mask_ny - 1; j >= 0; j--) {
				for (int i = 0; i < mask_nx; i++) { if (i > 0) mb_gmt_text_put(output,","); mb_gmt_text_put(output,"%1d", mask[i + j * mask_nx]); }
				mb_gmt_text_put(output,"\n");
			}
			mb_gmt_text_put(output,"\"}");
			break;
		case XML: default: break;
		}
	}

	if (backscatter) {
		char amp_string[MB_PATH_MAXLINE];
		char ss_string[MB_PATH_MAXLINE];
		switch (output_format) {
		case FREE_TEXT:
			mb_gmt_text_put(output, "\nBackscatter:\n");
			if (bs_pings == 0) {
				mb_gmt_text_put(output, "Level information not available%s\n",
								bs_pings_unavailable > 0 ? " for this format" : "");
				break;
			}
			mb_gmt_text_put(output, "Pings with level information:         %8d\n", bs_pings);
			for (int i = 0; i < bs_nstates; i++) {
				mbinfo_bs_state_string(bs_amp_states[i], amp_string, sizeof(amp_string));
				mbinfo_bs_state_string(bs_ss_states[i], ss_string, sizeof(ss_string));
				mb_gmt_text_put(output, "Applied to beam amplitude (%d pings):  %s\n", bs_state_pings[i], amp_string);
				mb_gmt_text_put(output, "Applied to sidescan       (%d pings):  %s\n", bs_state_pings[i], ss_string);
			}
			if (bs_sectors_max > 0)
				mb_gmt_text_put(output, "Transmit sectors per ping (max):      %8d\n", bs_sectors_max);
			if (bs_frequency_set)
				mb_gmt_text_put(output, "Sector frequency:            %10.3f %10.3f kHz\n", 0.001 * bs_frequency_min,
								0.001 * bs_frequency_max);
			if (bs_pulse_set)
				mb_gmt_text_put(output, "Pulse length:                %10.4f %10.4f ms\n", 1000.0 * bs_pulse_min, 1000.0 * bs_pulse_max);
			if (bs_absorption_set)
				mb_gmt_text_put(output, "Absorption:                  %10.3f %10.3f dB/km\n", bs_absorption_min, bs_absorption_max);
			if (bs_sl_set)
				mb_gmt_text_put(output, "Source level applied:        %10.2f %10.2f dB\n", bs_sl_min, bs_sl_max);
			if (bs_rs_set)
				mb_gmt_text_put(output, "Receiver sensitivity applied:%10.2f %10.2f dB\n", bs_rs_min, bs_rs_max);
			if (bs_normal_set) {
				mb_gmt_text_put(output, "BS normal incidence (BSN):   %10.2f %10.2f dB\n", bs_normal_min, bs_normal_max);
				mb_gmt_text_put(output, "BS oblique incidence (BSO):  %10.2f %10.2f dB\n", bs_oblique_min, bs_oblique_max);
			}
			if (bs_calibration_set)
				mb_gmt_text_put(output, "Calibration offset:          %10.2f %10.2f dB\n", bs_calibration_min, bs_calibration_max);
			break;
		case JSON:
			mb_gmt_text_put(output, ",\n\"backscatter\": {\n");
			mb_gmt_text_put(output, "\"pings_with_level_information\": \"%d\"", bs_pings);
			if (bs_nstates > 0) {
				mb_gmt_text_put(output, ",\n\"level_states\": [");
				for (int i = 0; i < bs_nstates; i++) {
					mbinfo_bs_state_string(bs_amp_states[i], amp_string, sizeof(amp_string));
					mbinfo_bs_state_string(bs_ss_states[i], ss_string, sizeof(ss_string));
					mb_gmt_text_put(output, "%s\n{\"pings\": \"%d\", \"amplitude\": \"%s\", \"sidescan\": \"%s\"}", i > 0 ? "," : "",
									bs_state_pings[i], amp_string, ss_string);
				}
				mb_gmt_text_put(output, "\n]");
			}
			if (bs_sectors_max > 0)
				mb_gmt_text_put(output, ",\n\"max_transmit_sectors\": \"%d\"", bs_sectors_max);
			if (bs_frequency_set)
				mb_gmt_text_put(output, ",\n\"minimum_frequency_khz\": \"%.3f\",\n\"maximum_frequency_khz\": \"%.3f\"",
								0.001 * bs_frequency_min, 0.001 * bs_frequency_max);
			if (bs_pulse_set)
				mb_gmt_text_put(output, ",\n\"minimum_pulse_length_ms\": \"%.4f\",\n\"maximum_pulse_length_ms\": \"%.4f\"",
								1000.0 * bs_pulse_min, 1000.0 * bs_pulse_max);
			if (bs_absorption_set)
				mb_gmt_text_put(output, ",\n\"minimum_absorption_db_km\": \"%.3f\",\n\"maximum_absorption_db_km\": \"%.3f\"",
								bs_absorption_min, bs_absorption_max);
			if (bs_sl_set)
				mb_gmt_text_put(output, ",\n\"minimum_source_level_db\": \"%.2f\",\n\"maximum_source_level_db\": \"%.2f\"",
								bs_sl_min, bs_sl_max);
			if (bs_rs_set)
				mb_gmt_text_put(output, ",\n\"minimum_receiver_sensitivity_db\": \"%.2f\",\n\"maximum_receiver_sensitivity_db\": \"%.2f\"",
								bs_rs_min, bs_rs_max);
			if (bs_normal_set)
				mb_gmt_text_put(output, ",\n\"minimum_bsn_db\": \"%.2f\",\n\"maximum_bsn_db\": \"%.2f\""
								",\n\"minimum_bso_db\": \"%.2f\",\n\"maximum_bso_db\": \"%.2f\"",
								bs_normal_min, bs_normal_max, bs_oblique_min, bs_oblique_max);
			if (bs_calibration_set)
				mb_gmt_text_put(output, ",\n\"minimum_calibration_offset_db\": \"%.2f\",\n\"maximum_calibration_offset_db\": \"%.2f\"",
								bs_calibration_min, bs_calibration_max);
			mb_gmt_text_put(output, "\n}");
			break;
		case XML:
			mb_gmt_text_put(output, "\t<backscatter>\n");
			mb_gmt_text_put(output, "\t\t<pings_with_level_information>%d</pings_with_level_information>\n", bs_pings);
			for (int i = 0; i < bs_nstates; i++) {
				mbinfo_bs_state_string(bs_amp_states[i], amp_string, sizeof(amp_string));
				mbinfo_bs_state_string(bs_ss_states[i], ss_string, sizeof(ss_string));
				mb_gmt_text_put(output, "\t\t<level_state>\n\t\t\t<pings>%d</pings>\n\t\t\t<amplitude>%s</amplitude>\n"
								"\t\t\t<sidescan>%s</sidescan>\n\t\t</level_state>\n", bs_state_pings[i], amp_string, ss_string);
			}
			if (bs_sectors_max > 0)
				mb_gmt_text_put(output, "\t\t<max_transmit_sectors>%d</max_transmit_sectors>\n", bs_sectors_max);
			if (bs_frequency_set)
				mb_gmt_text_put(output, "\t\t<minimum_frequency_khz>%.3f</minimum_frequency_khz>\n"
								"\t\t<maximum_frequency_khz>%.3f</maximum_frequency_khz>\n", 0.001 * bs_frequency_min,
								0.001 * bs_frequency_max);
			if (bs_pulse_set)
				mb_gmt_text_put(output, "\t\t<minimum_pulse_length_ms>%.4f</minimum_pulse_length_ms>\n"
								"\t\t<maximum_pulse_length_ms>%.4f</maximum_pulse_length_ms>\n", 1000.0 * bs_pulse_min,
								1000.0 * bs_pulse_max);
			if (bs_absorption_set)
				mb_gmt_text_put(output, "\t\t<minimum_absorption_db_km>%.3f</minimum_absorption_db_km>\n"
								"\t\t<maximum_absorption_db_km>%.3f</maximum_absorption_db_km>\n", bs_absorption_min,
								bs_absorption_max);
			if (bs_sl_set)
				mb_gmt_text_put(output, "\t\t<minimum_source_level_db>%.2f</minimum_source_level_db>\n"
								"\t\t<maximum_source_level_db>%.2f</maximum_source_level_db>\n", bs_sl_min, bs_sl_max);
			if (bs_rs_set)
				mb_gmt_text_put(output, "\t\t<minimum_receiver_sensitivity_db>%.2f</minimum_receiver_sensitivity_db>\n"
								"\t\t<maximum_receiver_sensitivity_db>%.2f</maximum_receiver_sensitivity_db>\n", bs_rs_min, bs_rs_max);
			if (bs_normal_set)
				mb_gmt_text_put(output, "\t\t<minimum_bsn_db>%.2f</minimum_bsn_db>\n\t\t<maximum_bsn_db>%.2f</maximum_bsn_db>\n"
								"\t\t<minimum_bso_db>%.2f</minimum_bso_db>\n\t\t<maximum_bso_db>%.2f</maximum_bso_db>\n",
								bs_normal_min, bs_normal_max, bs_oblique_min, bs_oblique_max);
			if (bs_calibration_set)
				mb_gmt_text_put(output, "\t\t<minimum_calibration_offset_db>%.2f</minimum_calibration_offset_db>\n"
								"\t\t<maximum_calibration_offset_db>%.2f</maximum_calibration_offset_db>\n", bs_calibration_min,
								bs_calibration_max);
			mb_gmt_text_put(output, "\t</backscatter>\n");
			break;
		default:
			break;
		}
	}

	switch (output_format) {
	case FREE_TEXT: break;
	case JSON:      mb_gmt_text_put(output,"}\n"); break;
	case XML:       mb_gmt_text_put(output,"</mbinfo>\n"); break;
	default: break;
	}

	const int output_failed = mb_gmt_text_end(output);
	output = NULL;	/* closed: Return() must not close it again */
	if (output_failed) {
		GMT_Report(API, GMT_MSG_ERROR, "Writing the listing failed\n");
		Return(GMT_RUNTIME_ERROR);
	}

	mb_freed(verbose, __FILE__, __LINE__, (void **)&bathmeantot, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_sector, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_frequency, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_pulse_length, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_absorption, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_source_level, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_receive_sensitivity, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_tvg, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_ss_mean, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bs_rx_angle, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&bathvartot,  &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&nbathvartot, &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&ampmeantot,  &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&ampvartot,   &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&nampvartot,  &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&ssmeantot,   &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&ssvartot,    &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&nssvartot,   &error);
	mb_freed(verbose, __FILE__, __LINE__, (void **)&mask,        &error);

	if (mb_memory_list(verbose, &error) == MB_FAILURE)
		fprintf(stderr, "Program %s completed but leaked memory\n", THIS_MODULE_NAME);

	Return(GMT_NOERROR);
}
/* end mbinfo.c */
