// neocscp_launcher.c — NeoCSCP 常駐アプリの起動ラッパー（Mach-O）
//
// macOS 26 の LaunchServices は、主実行ファイルがシェルスクリプトのバンドルを
// 起動しない（open が成功を返してもプロセスが立たない。2026-11-28 実測）。
// そのため配備時はこの小さな C プログラムを主実行ファイルとしてコンパイルし、
// 実バイナリ（<machine>-real）を常駐条件で exec する。
//
// 振る舞い（パスは全て argv[0] から導出するので配置先に依存しない）:
//   bundle   = <DEST_ROOT>/<machine>.app        （argv[0] の ../.. ）
//   DEST_ROOT= bundle の親ディレクトリ
//   - ロムを読む場所はここでは決めない（ハードコード禁止）。実バイナリが
//     --home-ini の記録（無ければ初回ウィザード）から解決して
//     NEO_CSCP_X1_ROM_HOME を自分で設定する（TEM-0155）。
//   - 作業ディレクトリは DEST_ROOT へ変更する（チェックアウトへの依存は無い:
//     アプリが読む資産はすべてバンドル内の Resources にある。TEM-0242）
//   - stdout/stderr はアプリのサポート領域へ追記リダイレクト
//     (~/Library/Application Support/NeoCSCP/logs/last-launch.log)。
//     バンドルの隣にログを作らない（配布フォルダは .app だけを持つ。TEM-0242）
//   - exec: <bundle>/Contents/MacOS/<machine>-real --machine <machine>
//           --config <the one ini> --home-ini <the one ini>
//
// TEM-0242: 設定は 1 個の ini に一本化された（config/ フォルダは廃止）。
// その 1 個は次の順で決める:
//   1. バンドルの隣 <DEST_ROOT>/<machine>.ini（配備がここに書く）
//   2. バンドル内 <bundle>/Contents/Resources/<machine>.ini（バンドルは自己完結。
//      ここはコピーして隣かサポート領域へ置く）
//   3. アプリのサポート領域 ~/Library/Application Support/NeoCSCP/<machine>.ini
//      （隣が書けない時の書き込み先。実バイナリが [home] の記録をここへ書く）
//
// 注意: パス導出に basename(3)/dirname(3) を使わないこと。macOS の dirname は
// 内部静的バッファへのポインタを返し、後続の呼び出しで上書きされるため、
// 導出途中のポインタが壊れて exec 先パスが化ける（2026-11-28 実測の不具合）。
// 自前バッファ上で strrchr により末尾要素を切り落とす方式に統一する。
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// path の末尾要素を切り落とし、切り落とした要素を leaf にコピーする。
// 成功したら 0、'/' が無ければ -1。
static int strip_last(char *path, char *leaf, size_t leaf_size) {
    char *slash = strrchr(path, '/');
    if (slash == NULL) return -1;
    if (leaf != NULL && leaf_size > 0) {
        snprintf(leaf, leaf_size, "%s", slash + 1);
    }
    *slash = '\0';
    return 0;
}

// ディレクトリを 1 段作る（既存なら成功）。
static int make_dir(const char *path) {
    if (mkdir(path, 0755) == 0) return 0;
    if (errno == EEXIST) return 0;
    return -1;
}

// ファイルのコピー（親ディレクトリは既に存在するものとする）。
static int copy_file(const char *from, const char *to) {
    FILE *in = fopen(from, "rb");
    if (in == NULL) return -1;
    FILE *out = fopen(to, "wb");
    if (out == NULL) { fclose(in); return -1; }
    char buffer[65536];
    size_t got;
    int failed = 0;
    while ((got = fread(buffer, 1, sizeof(buffer), in)) > 0) {
        if (fwrite(buffer, 1, got, out) != got) { failed = 1; break; }
    }
    if (ferror(in)) failed = 1;
    fclose(in);
    fclose(out);
    if (failed) { remove(to); return -1; }
    return 0;
}

int main(int argc, char **argv) {
    // 起動経路の切り分け用デバッグ記録（/tmp は常に書ける）
    {
        FILE *dbg = fopen("/tmp/neocscp-launcher-debug.log", "a");
        if (dbg != NULL) {
            fprintf(dbg, "launcher start argc=%d argv0=%s pid=%d\n",
                    argc, argv[0] != NULL ? argv[0] : "(null)", (int)getpid());
            fclose(dbg);
        }
    }
    char exe[PATH_MAX];
    if (realpath(argv[0], exe) == NULL) return 1;

    // exe = <DEST_ROOT>/<machine>.app/Contents/MacOS/<machine>
    char macos_dir[PATH_MAX], machine[256];
    snprintf(macos_dir, sizeof(macos_dir), "%s", exe);
    if (strip_last(macos_dir, machine, sizeof(machine)) != 0) return 1;

    char contents_dir[PATH_MAX], bundle[PATH_MAX], dest_root[PATH_MAX];
    snprintf(contents_dir, sizeof(contents_dir), "%s", macos_dir);
    if (strip_last(contents_dir, NULL, 0) != 0) return 1;   // .../Contents
    snprintf(bundle, sizeof(bundle), "%s", contents_dir);
    if (strip_last(bundle, NULL, 0) != 0) return 1;         // <DEST_ROOT>/<machine>.app
    snprintf(dest_root, sizeof(dest_root), "%s", bundle);
    if (strip_last(dest_root, NULL, 0) != 0) return 1;      // <DEST_ROOT>

    char logpath[PATH_MAX], real[PATH_MAX];
    snprintf(real, sizeof(real), "%s/%s-real", macos_dir, machine);

    // アプリのサポート領域（記録の書き込み先とログの場所）。
    const char *user_home = getenv("HOME");
    if (user_home == NULL) user_home = "";
    char support_dir[PATH_MAX], support_logs[PATH_MAX];
    snprintf(support_dir, sizeof(support_dir),
             "%s/Library/Application Support/NeoCSCP", user_home);
    snprintf(support_logs, sizeof(support_logs), "%s/logs", support_dir);
    // 検証用: ログの場所を外から指定できる（テストは作業領域へ書く）。
    const char *log_override = getenv("NEO_CSCP_LAUNCH_LOG");
    if (log_override != NULL && log_override[0] != '\0') {
        snprintf(logpath, sizeof(logpath), "%s", log_override);
    } else {
        snprintf(logpath, sizeof(logpath), "%s/last-launch.log", support_logs);
    }

    // 設定の 1 個の ini（TEM-0242）。
    char neighbour[PATH_MAX], internal[PATH_MAX], ini[PATH_MAX];
    snprintf(neighbour, sizeof(neighbour), "%s/%s.ini", dest_root, machine);
    snprintf(internal, sizeof(internal), "%s/Contents/Resources/%s.ini", bundle, machine);
    if (access(neighbour, R_OK) == 0) {
        // 1. バンドルの隣の ini（配備が置く場所）。
        snprintf(ini, sizeof(ini), "%s", neighbour);
    } else if (access(internal, R_OK) == 0) {
        // 2. バンドル内の ini（バンドルは自己完結）。隣へ写す。
        if (copy_file(internal, neighbour) == 0) {
            snprintf(ini, sizeof(ini), "%s", neighbour);
        } else {
            make_dir(support_dir);
            snprintf(ini, sizeof(ini), "%s/%s.ini", support_dir, machine);
            copy_file(internal, ini);
        }
    } else {
        // 3. サポート領域（隣にもバンドルにも無いとき）。
        make_dir(support_dir);
        snprintf(ini, sizeof(ini), "%s/%s.ini", support_dir, machine);
    }

    // 作業ディレクトリはバンドルの親（チェックアウトではない）。
    if (chdir(dest_root) != 0) { /* 失敗しても起動は続ける */ }

    // ログはアプリのサポート領域へ（バンドルの隣には作らない）。
    make_dir(support_dir);
    if (log_override == NULL || log_override[0] == '\0') {
        make_dir(support_logs);
    }
    {
        // freopen は失敗すると stdout を閉じてしまうため、dup2 を使う。
        FILE *logfp = fopen(logpath, "a");
        if (logfp != NULL) {
            dup2(fileno(logfp), STDOUT_FILENO);
            dup2(fileno(logfp), STDERR_FILENO);
            fclose(logfp);
        }
    }

    char *args[] = { real, "--machine", machine, "--config", ini, "--home-ini", ini, NULL };
    execv(real, args);
    // exec 失敗時のみここへ来る
    {
        FILE *dbg = fopen("/tmp/neocscp-launcher-debug.log", "a");
        if (dbg != NULL) {
            fprintf(dbg, "execv failed real=%s errno=%d\n", real, errno);
            fclose(dbg);
        }
    }
    return 1;
}
