#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "scheduler.h"

#define COL_DARK   0x5B4632
#define COL_CREAM  0xF4D9A0
#define COL_ORANGE 0xC8792C
#define NCOLS      8
#define NMETRICS   6

static Process procs[MAX_PROC];
static int     nproc = 0;
static Result  result, cmp[ALGO_COUNT];
static int     have_result = 0, have_cmp = 0, result_cpus = 1, result_algo = 0;
static int     anim_t = 0;
static guint   anim_id = 0;

static GtkWidget *win, *spin_cpu, *combo_algo, *spin_q, *spin_rand;
static GtkWidget *spin_arr, *spin_burst, *spin_prio;
static GtkWidget *draw, *cdraw, *lbl_metrics, *tree, *notebook, *chk_anim, *cmb_metric;
static GtkListStore *store;

static const char *METRIC_NAMES[NMETRICS] = {
    "Avg Waiting Time", "Avg Turnaround Time", "Avg Response Time",
    "CPU Utilization (%)", "Preemptions", "Fairness (Jain index)"
};

static const char *CSS =
"window, dialog { background-color: #F4D9A0; }"
"label { color: #5B4632; }"
"label.header { background-color: #5B4632; color: #F4D9A0; padding: 14px 18px;"
"               font-size: 20px; font-weight: bold; }"
"label.metrics { background-color: #5B4632; color: #F4D9A0; padding: 10px;"
"                border-radius: 6px; font-weight: bold; }"
"button { background-image: none; background-color: #C8792C; color: #F4D9A0;"
"         border: 2px solid #5B4632; border-radius: 6px; padding: 5px 12px;"
"         font-weight: bold; }"
"button label { color: #F4D9A0; }"
"button:hover { background-color: #5B4632; }"
"spinbutton, combobox, entry { background-color: #F4D9A0; color: #5B4632;"
"         border: 1px solid #5B4632; }"
"check { background-color: #F4D9A0; border: 1px solid #5B4632; }"
"check:checked { background-color: #C8792C; }"
"treeview { background-color: #F4D9A0; color: #5B4632; }"
"treeview:selected { background-color: #C8792C; color: #F4D9A0; }"
"treeview header button { background-color: #5B4632; color: #F4D9A0;"
"         border-radius: 0; border: none; }"
"notebook header { background-color: #F4D9A0; }"
"notebook tab { background-color: #C8792C; padding: 6px 16px; }"
"notebook tab:checked { background-color: #5B4632; }"
"notebook tab label { color: #F4D9A0; font-weight: bold; }"
"scrolledwindow { border: 2px solid #5B4632; }";

/* ---------- helpers ---------- */
static void set_hex(cairo_t *cr, unsigned hex)
{
    cairo_set_source_rgb(cr, ((hex >> 16) & 255) / 255.0,
                             ((hex >> 8) & 255) / 255.0,
                             (hex & 255) / 255.0);
}

static void show_info(const char *msg)
{
    GtkWidget *m = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
        GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "%s", msg);
    gtk_dialog_run(GTK_DIALOG(m));
    gtk_widget_destroy(m);
}

static void stop_anim(void)
{
    if (anim_id) { g_source_remove(anim_id); anim_id = 0; }
}

static void refresh_store(void)
{
    gtk_list_store_clear(store);
    for (int i = 0; i < nproc; i++) {
        char c[NCOLS][16];
        Process *p = &procs[i];
        snprintf(c[0], 16, "P%d", p->pid);
        snprintf(c[1], 16, "%d", p->arrival);
        snprintf(c[2], 16, "%d", p->burst);
        snprintf(c[3], 16, "%d", p->priority);
        if (have_result) {
            snprintf(c[4], 16, "%d", p->start);
            snprintf(c[5], 16, "%d", p->finish);
            snprintf(c[6], 16, "%d", p->waiting);
            snprintf(c[7], 16, "%d", p->turnaround);
        } else for (int k = 4; k < 8; k++) snprintf(c[k], 16, "-");
        GtkTreeIter it;
        gtk_list_store_append(store, &it);
        gtk_list_store_set(store, &it, 0, c[0], 1, c[1], 2, c[2], 3, c[3],
                           4, c[4], 5, c[5], 6, c[6], 7, c[7], -1);
    }
}

static void workload_changed(void)
{
    stop_anim();
    have_result = 0;
    have_cmp = 0;
    refresh_store();
    gtk_widget_queue_draw(draw);
    gtk_widget_queue_draw(cdraw);
}

static double metric_value(const Result *r, int m)
{
    switch (m) {
    case 0: return r->avg_wait;
    case 1: return r->avg_tat;
    case 2: return r->avg_resp;
    case 3: return r->util;
    case 4: return r->preemptions;
    default: return r->fairness;
    }
}
static int higher_better(int m) { return m == 3 || m == 5; }

static void center_text(cairo_t *cr, double cx, double y, const char *s)
{
    cairo_text_extents_t te;
    cairo_text_extents(cr, s, &te);
    cairo_move_to(cr, cx - te.width / 2 - te.x_bearing, y);
    cairo_show_text(cr, s);
}

/* ---------- workload buttons ---------- */
static void on_add(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (nproc >= MAX_PROC) return;
    Process *p = &procs[nproc];
    memset(p, 0, sizeof *p);
    p->pid      = nproc + 1;
    p->arrival  = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_arr));
    p->burst    = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_burst));
    p->priority = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_prio));
    nproc++;
    workload_changed();
}

static void on_delete(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    GtkTreeModel *m; GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, &m, &it)) {
        show_info("Select a row in the table first.");
        return;
    }
    GtkTreePath *p = gtk_tree_model_get_path(m, &it);
    int idx = gtk_tree_path_get_indices(p)[0];
    gtk_tree_path_free(p);
    for (int k = idx; k < nproc - 1; k++) procs[k] = procs[k + 1];
    nproc--;
    for (int k = 0; k < nproc; k++) procs[k].pid = k + 1;
    workload_changed();
}

static void on_random(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    nproc = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_rand));
    if (nproc > MAX_PROC) nproc = MAX_PROC;
    for (int i = 0; i < nproc; i++) {
        memset(&procs[i], 0, sizeof procs[i]);
        procs[i].pid      = i + 1;
        procs[i].arrival  = rand() % 10;
        procs[i].burst    = 2 + rand() % 10;
        procs[i].priority = 1 + rand() % 5;
    }
    workload_changed();
    gtk_label_set_text(GTK_LABEL(lbl_metrics), "Random workload created. Press RUN or COMPARE ALL.");
}

static void on_clear(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    nproc = 0;
    workload_changed();
    gtk_label_set_text(GTK_LABEL(lbl_metrics), "Workload cleared.");
}

static void on_load(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Load workload CSV (arrival,burst,priority)",
        GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, NULL);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        FILE *f = fopen(fn, "r");
        if (f) {
            char line[256];
            int n = 0;
            while (n < MAX_PROC && fgets(line, sizeof line, f)) {
                int a, b, p;
                if (sscanf(line, " %d , %d , %d", &a, &b, &p) == 3 && b >= 1 && a >= 0) {
                    if (p < 1) p = 1;
                    if (p > 9) p = 9;
                    memset(&procs[n], 0, sizeof procs[n]);
                    procs[n].pid = n + 1;
                    procs[n].arrival = a;
                    procs[n].burst = b;
                    procs[n].priority = p;
                    n++;
                }
            }
            fclose(f);
            nproc = n;
            workload_changed();
            char buf[128];
            snprintf(buf, sizeof buf, "Loaded %d processes from file.", n);
            gtk_label_set_text(GTK_LABEL(lbl_metrics), buf);
        }
        g_free(fn);
    }
    gtk_widget_destroy(dlg);
}

static void on_save(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (!have_result) { show_info("Run the scheduler first!"); return; }
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Save results as CSV",
        GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_SAVE,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), "results.csv");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        FILE *f = fopen(fn, "w");
        if (f) {
            fprintf(f, "Algorithm,%s\nCPUs,%d\n\n", algo_name((Algo)result_algo), result_cpus);
            fprintf(f, "PID,Arrival,Burst,Priority,Start,Finish,Waiting,Turnaround,Response\n");
            for (int i = 0; i < nproc; i++) {
                Process *p = &procs[i];
                fprintf(f, "P%d,%d,%d,%d,%d,%d,%d,%d,%d\n", p->pid, p->arrival, p->burst,
                        p->priority, p->start, p->finish, p->waiting, p->turnaround, p->response);
            }
            fprintf(f, "\nAvgWaiting,%.3f\nAvgTurnaround,%.3f\nAvgResponse,%.3f\n",
                    result.avg_wait, result.avg_tat, result.avg_resp);
            fprintf(f, "Utilization%%,%.2f\nThroughput,%.4f\nPreemptions,%d\nFairness,%.4f\nMakespan,%d\n",
                    result.util, result.throughput, result.preemptions, result.fairness, result.makespan);
            if (have_cmp) {
                fprintf(f, "\nCOMPARISON\nAlgorithm,AvgWaiting,AvgTurnaround,AvgResponse,Util%%,Preemptions,Fairness\n");
                for (int a = 0; a < ALGO_COUNT; a++)
                    fprintf(f, "%s,%.3f,%.3f,%.3f,%.2f,%d,%.4f\n", algo_name((Algo)a),
                            cmp[a].avg_wait, cmp[a].avg_tat, cmp[a].avg_resp,
                            cmp[a].util, cmp[a].preemptions, cmp[a].fairness);
            }
            fclose(f);
        }
        g_free(fn);
    }
    gtk_widget_destroy(dlg);
}

/* ---------- run / compare ---------- */
static gboolean on_tick(gpointer d)
{
    (void)d;
    anim_t++;
    gtk_widget_queue_draw(draw);
    if (anim_t >= result.makespan) { anim_id = 0; return G_SOURCE_REMOVE; }
    return G_SOURCE_CONTINUE;
}

static void on_run(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (nproc == 0) { show_info("Add some processes first!"); return; }
    int ncpu = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_cpu));
    int algo = gtk_combo_box_get_active(GTK_COMBO_BOX(combo_algo));
    int q    = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_q));

    stop_anim();
    run_schedule(procs, nproc, ncpu, (Algo)algo, q, &result);
    have_result = 1;
    result_cpus = result.ncpu;
    result_algo = algo;

    char buf[320];
    snprintf(buf, sizeof buf,
        "[%s]  Avg Waiting: %.2f   Avg Turnaround: %.2f   Avg Response: %.2f\n"
        "CPU Utilization: %.1f%%   Preemptions: %d   Fairness: %.3f   Makespan: %d",
        algo_name((Algo)algo), result.avg_wait, result.avg_tat, result.avg_resp,
        result.util, result.preemptions, result.fairness, result.makespan);
    gtk_label_set_text(GTK_LABEL(lbl_metrics), buf);

    int need_w = 70 + 20 + result.makespan * 16;
    if (need_w < 600) need_w = 600;
    gtk_widget_set_size_request(draw, need_w, 90 + result_cpus * 50);

    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(chk_anim)) && result.makespan > 0) {
        anim_t = 0;
        anim_id = g_timeout_add(150, on_tick, NULL);
    } else {
        anim_t = result.makespan;
    }
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), 0);
    refresh_store();
    gtk_widget_queue_draw(draw);
}

static void on_compare(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (nproc == 0) { show_info("Add some processes first!"); return; }
    int ncpu = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_cpu));
    int q    = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin_q));

    for (int a = 0; a < ALGO_COUNT; a++) {
        Process tmp[MAX_PROC];
        memcpy(tmp, procs, sizeof(Process) * nproc);
        run_schedule(tmp, nproc, ncpu, (Algo)a, q, &cmp[a]);
    }
    have_cmp = 1;

    int bw = 0, bf = 0;
    for (int a = 1; a < ALGO_COUNT; a++) {
        if (cmp[a].avg_wait < cmp[bw].avg_wait - 1e-9) bw = a;
        if (cmp[a].fairness > cmp[bf].fairness + 1e-9) bf = a;
    }
    char buf[320];
    snprintf(buf, sizeof buf,
        "Compared %d algorithms on %d CPU(s), %d processes.\n"
        "Lowest avg waiting: %s (%.2f)   Highest fairness: %s (%.3f)   AQAS: wait %.2f, fairness %.3f",
        ALGO_COUNT, ncpu, nproc, algo_name((Algo)bw), cmp[bw].avg_wait,
        algo_name((Algo)bf), cmp[bf].fairness, cmp[0].avg_wait, cmp[0].fairness);
    gtk_label_set_text(GTK_LABEL(lbl_metrics), buf);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), 1);
    gtk_widget_queue_draw(cdraw);
}

static void on_metric_changed(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    gtk_widget_queue_draw(cdraw);
}

/* ---------- Gantt chart ---------- */
static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer d)
{
    (void)d;
    int W = gtk_widget_get_allocated_width(w);
    int H = gtk_widget_get_allocated_height(w);

    set_hex(cr, COL_CREAM);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 13);

    if (!have_result) {
        set_hex(cr, COL_DARK);
        cairo_move_to(cr, 20, 40);
        cairo_show_text(cr, "Gantt chart will appear here after you press RUN SCHEDULER.");
        return FALSE;
    }

    int left = 70, top = 20, rowh = 50, bar = 34;
    int span = result.makespan > 0 ? result.makespan : 1;
    double scale = (double)(W - left - 20) / span;

    for (int c = 0; c < result_cpus; c++) {
        int y = top + c * rowh;
        char lab[32];
        set_hex(cr, COL_DARK);
        cairo_set_font_size(cr, 13);
        snprintf(lab, sizeof lab, "CPU %d", c);
        cairo_move_to(cr, 10, y + 16);
        cairo_show_text(cr, lab);
        cairo_set_font_size(cr, 10);
        snprintf(lab, sizeof lab, "%.0f%% busy", 100.0 * result.cpu_busy[c] / span);
        cairo_move_to(cr, 10, y + 30);
        cairo_show_text(cr, lab);
        cairo_set_line_width(cr, 1);
        cairo_rectangle(cr, left, y, span * scale, bar);
        cairo_stroke(cr);
    }
    cairo_set_font_size(cr, 13);

    for (int i = 0; i < result.nslices; i++) {
        Slice *s = &result.slices[i];
        int ve = s->end < anim_t ? s->end : anim_t;      /* animation clip */
        if (ve <= s->start) continue;
        double x  = left + s->start * scale;
        double wd = (ve - s->start) * scale;
        int y = top + s->cpu * rowh;

        double f = (s->pid % 5) / 5.0 * 0.85;
        double r1 = ((COL_ORANGE >> 16) & 255) / 255.0, g1 = ((COL_ORANGE >> 8) & 255) / 255.0, b1 = (COL_ORANGE & 255) / 255.0;
        double r2 = ((COL_DARK >> 16) & 255) / 255.0,   g2 = ((COL_DARK >> 8) & 255) / 255.0,   b2 = (COL_DARK & 255) / 255.0;
        cairo_set_source_rgb(cr, r1 * (1 - f) + r2 * f, g1 * (1 - f) + g2 * f, b1 * (1 - f) + b2 * f);
        cairo_rectangle(cr, x, y, wd, bar);
        cairo_fill_preserve(cr);
        set_hex(cr, COL_DARK);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);

        char lab[16]; snprintf(lab, sizeof lab, "P%d", s->pid);
        cairo_text_extents_t te;
        cairo_text_extents(cr, lab, &te);
        if (te.width + 4 < wd) {
            set_hex(cr, COL_CREAM);
            cairo_move_to(cr, x + (wd - te.width) / 2, y + bar / 2 + te.height / 2);
            cairo_show_text(cr, lab);
        }
    }

    /* time axis */
    int axis_y = top + result_cpus * rowh + 5;
    int step = (span + 39) / 40;
    if (step < 1) step = 1;
    set_hex(cr, COL_DARK);
    cairo_set_font_size(cr, 11);
    cairo_set_line_width(cr, 1);
    for (int t = 0; t <= span; t += step) {
        double x = left + t * scale;
        cairo_move_to(cr, x, axis_y);
        cairo_line_to(cr, x, axis_y + 6);
        cairo_stroke(cr);
        char lab[16]; snprintf(lab, sizeof lab, "%d", t);
        cairo_move_to(cr, x - 4, axis_y + 20);
        cairo_show_text(cr, lab);
    }

    /* time cursor while animating */
    if (anim_t < result.makespan) {
        set_hex(cr, COL_ORANGE);
        cairo_set_line_width(cr, 2.5);
        double x = left + anim_t * scale;
        cairo_move_to(cr, x, top - 8);
        cairo_line_to(cr, x, axis_y);
        cairo_stroke(cr);
    }
    return FALSE;
}

/* ---------- comparison bar chart ---------- */
static gboolean on_cdraw(GtkWidget *w, cairo_t *cr, gpointer d)
{
    (void)d;
    int W = gtk_widget_get_allocated_width(w);
    int H = gtk_widget_get_allocated_height(w);

    set_hex(cr, COL_CREAM);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 13);

    if (!have_cmp) {
        set_hex(cr, COL_DARK);
        cairo_move_to(cr, 20, 40);
        cairo_show_text(cr, "Press COMPARE ALL to compare every algorithm on this workload.");
        return FALSE;
    }

    int m = gtk_combo_box_get_active(GTK_COMBO_BOX(cmb_metric));
    if (m < 0) m = 0;

    double v[ALGO_COUNT], maxv = 0;
    int best = 0;
    for (int a = 0; a < ALGO_COUNT; a++) {
        v[a] = metric_value(&cmp[a], m);
        if (v[a] > maxv) maxv = v[a];
        if (a > 0) {
            int bt = higher_better(m) ? v[a] > v[best] + 1e-9 : v[a] < v[best] - 1e-9;
            if (bt) best = a;
        }
    }
    if (maxv <= 0) maxv = 1;

    char title[128];
    snprintf(title, sizeof title, "%s  (%s is better)  -  best: %s",
             METRIC_NAMES[m], higher_better(m) ? "higher" : "lower", algo_name((Algo)best));
    set_hex(cr, COL_DARK);
    cairo_set_font_size(cr, 15);
    cairo_move_to(cr, 20, 28);
    cairo_show_text(cr, title);

    int ml = 30, mr = 30, mt = 60, mb = 40;
    double slot = (double)(W - ml - mr) / ALGO_COUNT;
    double bw = slot * 0.6;
    double ph = H - mt - mb;
    if (ph < 20) ph = 20;

    cairo_set_font_size(cr, 12);
    for (int a = 0; a < ALGO_COUNT; a++) {
        double h = v[a] / maxv * ph;
        double x = ml + a * slot + (slot - bw) / 2;
        double y = H - mb - h;
        char lab[32];

        set_hex(cr, a == best ? COL_ORANGE : COL_DARK);
        cairo_rectangle(cr, x, y, bw, h);
        cairo_fill_preserve(cr);
        set_hex(cr, COL_DARK);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);

        if (m == 4) snprintf(lab, sizeof lab, "%.0f", v[a]);
        else        snprintf(lab, sizeof lab, "%.2f", v[a]);
        center_text(cr, x + bw / 2, y - 6, lab);
        center_text(cr, x + bw / 2, H - mb + 20, algo_name((Algo)a));
    }
    set_hex(cr, COL_DARK);
    cairo_set_line_width(cr, 2);
    cairo_move_to(cr, ml, H - mb);
    cairo_line_to(cr, W - mr, H - mb);
    cairo_stroke(cr);
    return FALSE;
}

/* ---------- UI construction ---------- */
static GtkWidget *labeled_spin(GtkWidget *grid, int row, const char *text,
                               double min, double max, double val)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    GtkWidget *s = gtk_spin_button_new_with_range(min, max, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), val);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), s, 1, row, 1, 1);
    return s;
}

static GtkWidget *add_button(GtkWidget *box, const char *text, GCallback cb, int pad)
{
    GtkWidget *b = gtk_button_new_with_label(text);
    g_signal_connect(b, "clicked", cb, NULL);
    gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, pad);
    return b;
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    srand((unsigned)time(NULL));

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, CSS, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_USER);

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "AQAS v2 - n-CPU Scheduling Simulator");
    gtk_window_set_default_size(GTK_WINDOW(win), 1250, 780);
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *title = gtk_label_new("AQAS v2  -  Aging Quantum Affinity Scheduler  (n-CPU)");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(title), "header");
    gtk_box_pack_start(GTK_BOX(root), title, FALSE, FALSE, 0);

    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(body), 14);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    /* ---- left: controls ---- */
    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(body), left, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 7);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_box_pack_start(GTK_BOX(left), grid, FALSE, FALSE, 0);

    spin_cpu = labeled_spin(grid, 0, "Number of CPUs", 1, MAX_CPU, 2);

    GtkWidget *la = gtk_label_new("Algorithm");
    gtk_label_set_xalign(GTK_LABEL(la), 0);
    combo_algo = gtk_combo_box_text_new();
    for (int a = 0; a < ALGO_COUNT; a++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo_algo), algo_name((Algo)a));
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo_algo), 0);
    gtk_grid_attach(GTK_GRID(grid), la, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), combo_algo, 1, 1, 1, 1);

    spin_q     = labeled_spin(grid, 2, "RR Quantum", 1, 20, 3);
    spin_arr   = labeled_spin(grid, 3, "Arrival time", 0, 100, 0);
    spin_burst = labeled_spin(grid, 4, "Burst time", 1, 50, 5);
    spin_prio  = labeled_spin(grid, 5, "Priority (1=high)", 1, 9, 3);
    spin_rand  = labeled_spin(grid, 6, "Random count", 1, MAX_PROC, 8);

    add_button(left, "Add Process",       G_CALLBACK(on_add), 0);
    add_button(left, "Delete Selected",   G_CALLBACK(on_delete), 0);
    add_button(left, "Random Workload",   G_CALLBACK(on_random), 0);
    add_button(left, "Load CSV",          G_CALLBACK(on_load), 0);
    add_button(left, "Clear",             G_CALLBACK(on_clear), 0);

    chk_anim = gtk_check_button_new_with_label("Animate Gantt chart");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk_anim), TRUE);
    gtk_box_pack_start(GTK_BOX(left), chk_anim, FALSE, FALSE, 4);

    add_button(left, "RUN SCHEDULER",     G_CALLBACK(on_run), 0);
    add_button(left, "COMPARE ALL",       G_CALLBACK(on_compare), 0);
    add_button(left, "Save Results CSV",  G_CALLBACK(on_save), 0);

    /* ---- right: table + notebook + metrics ---- */
    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_box_pack_start(GTK_BOX(body), right, TRUE, TRUE, 0);

    store = gtk_list_store_new(NCOLS, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
        G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    const char *titles[NCOLS] = {"PID", "Arrival", "Burst", "Priority",
                                 "Start", "Finish", "Waiting", "Turnaround"};
    for (int i = 0; i < NCOLS; i++) {
        GtkCellRenderer *r = gtk_cell_renderer_text_new();
        GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(titles[i], r, "text", i, NULL);
        gtk_tree_view_column_set_expand(col, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tree), col);
    }
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(sw, -1, 190);
    gtk_container_add(GTK_CONTAINER(sw), tree);
    gtk_box_pack_start(GTK_BOX(right), sw, FALSE, FALSE, 0);

    notebook = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(right), notebook, TRUE, TRUE, 0);

    /* page 0: Gantt */
    draw = gtk_drawing_area_new();
    gtk_widget_set_size_request(draw, 600, 190);
    g_signal_connect(draw, "draw", G_CALLBACK(on_draw), NULL);
    GtkWidget *sw2 = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(sw2), draw);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), sw2, gtk_label_new("Gantt Chart"));

    /* page 1: comparison */
    GtkWidget *cbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(crow), gtk_label_new("Metric:"), FALSE, FALSE, 6);
    cdraw = gtk_drawing_area_new();
    gtk_widget_set_size_request(cdraw, -1, 260);
    g_signal_connect(cdraw, "draw", G_CALLBACK(on_cdraw), NULL);
    cmb_metric = gtk_combo_box_text_new();
    for (int i = 0; i < NMETRICS; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cmb_metric), METRIC_NAMES[i]);
    gtk_combo_box_set_active(GTK_COMBO_BOX(cmb_metric), 0);
    g_signal_connect(cmb_metric, "changed", G_CALLBACK(on_metric_changed), NULL);
    gtk_box_pack_start(GTK_BOX(crow), cmb_metric, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(cbox), crow, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(cbox), cdraw, TRUE, TRUE, 0);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), cbox, gtk_label_new("Comparison"));

    lbl_metrics = gtk_label_new("Add processes (or press Random Workload), then RUN or COMPARE ALL.");
    gtk_label_set_xalign(GTK_LABEL(lbl_metrics), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(lbl_metrics), "metrics");
    gtk_box_pack_start(GTK_BOX(right), lbl_metrics, FALSE, FALSE, 0);

    gtk_widget_show_all(win);
    gtk_main();
    return 0;
}
