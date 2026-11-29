/*
 * Core "bọc": libgcplayer.so tự nó cũng là một core libretro, mọi hàm retro_* chuyển tiếp sang core thật.
 *
 * Dùng cho core vẽ bằng OpenGL mà cần ngữ cảnh GL riêng (Play!, PS2). Core đó gọi
 * RETRO_ENVIRONMENT_SET_HW_SHARED_CONTEXT để frontend cấp cho nó một ngữ cảnh tách biệt (RetroArch làm vậy), nên nó
 * không dọn trạng thái GL sau khi vẽ. LibretroDroid không hỗ trợ lệnh đó: core và frontend dùng chung một ngữ cảnh.
 * Khi core vẽ xong còn để lại vertex array, buffer, scissor, blend... của nó; LibretroDroid vẽ khung hình ra màn hình
 * bằng mảng đỉnh phía client (glVertexAttribPointer với con trỏ thật) nên bị GL hiểu là offset trong buffer của core
 * và không vẽ được gì: game chạy nhưng màn hình đen.
 *
 * Lớp bọc chen vào đúng một chỗ: hàm video_refresh. Trước khi giao khung hình cho frontend, nó cất trạng thái GL của
 * core, đưa GL về trạng thái mặc định mà LibretroDroid cần, gọi frontend, rồi trả lại trạng thái cho core.
 */
#define _GNU_SOURCE
#include <jni.h>
#include <dlfcn.h>
#include <dirent.h>
#include <sched.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/resource.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <GLES3/gl3.h>
#include <android/log.h>

#define TAG "GameCenterPlayer"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)

/* Khung hình nằm sẵn trong framebuffer của frontend (libretro.h: RETRO_HW_FRAME_BUFFER_VALID) */
#define HW_FRAME_BUFFER_VALID ((void *)-1)

typedef void (*video_refresh_t)(const void *data, unsigned width, unsigned height, size_t pitch);

/* Framework::CJavaVM::SetJavaVM(JavaVM*) của Play! (tên đã mangle theo Itanium C++ ABI) */
static const char SET_JAVA_VM[] = "_ZN9Framework7CJavaVM9SetJavaVMEP7_JavaVM";

typedef size_t (*audio_batch_t)(const int16_t *data, size_t frames);

static void *g_core;
static video_refresh_t g_frontend_video;
static audio_batch_t g_frontend_audio;
static void (*g_core_run)(void);
static unsigned g_frames;

/* Đo tốc độ giả lập thật: số mẫu âm thanh core sinh ra mỗi giây so với tần số mẫu của nó (100% = đúng tốc độ máy thật) */
static double g_sample_rate;
static uint64_t g_audio_frames, g_video_frames;
static struct timespec g_measure_start;
static bool g_vm_pinned;
static unsigned g_runs;
static bool g_pin_core_threads;

static void *sym(const char *name)
{
    void *p = g_core != NULL ? dlsym(g_core, name) : NULL;
    if (p == NULL) LOGW("Lop boc: khong thay %s trong core", name);
    return p;
}

#define EXPORT __attribute__((visibility("default")))

#define FORWARD_VOID(name, params, args) \
    EXPORT void name params { void (*f) params = (void (*) params)sym(#name); if (f) f args; }
#define FORWARD(ret, name, params, args, fallback) \
    EXPORT ret name params { ret (*f) params = (ret (*) params)sym(#name); return f ? f args : (fallback); }

struct retro_system_av_info;

/* ------------------------------------------------------------------ Chuẩn bị core (gọi từ Kotlin) */

/*
 * Mở core trước khi LibretroDroid nạp. Core cần JavaVM (Play!: luồng giả lập gọi
 * Framework::CJavaVM::AttachCurrentThread; frontend libretro nạp core bằng dlopen nên JNI_OnLoad không chạy, JavaVM
 * rỗng và core sập) thì trao JavaVM và trả về true: GameActivity sẽ cho LibretroDroid nạp lớp bọc này thay cho core.
 * Core khác trả về false và được nạp thẳng như cũ.
 */
JNIEXPORT jboolean JNICALL
Java_com_khuongdoan_gamecenter_player_CoreHooks_prepare(JNIEnv *env, jclass clazz, jstring corePath)
{
    (void)clazz;
    JavaVM *vm = NULL;
    if ((*env)->GetJavaVM(env, &vm) != JNI_OK || vm == NULL) return JNI_FALSE;

    const char *path = (*env)->GetStringUTFChars(env, corePath, NULL);
    if (path == NULL) return JNI_FALSE;
    void *core = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (core == NULL) LOGW("dlopen %s: %s", path, dlerror());
    bool is_pcsx2 = strstr(path, "pcsx2") != NULL;
    (*env)->ReleaseStringUTFChars(env, corePath, path);
    if (core == NULL) return JNI_FALSE;

    void (*set_java_vm)(JavaVM *) = (void (*)(JavaVM *))dlsym(core, SET_JAVA_VM);
    /* Core PCSX2 (LRPS2) không cần JavaVM nhưng cần lớp bọc vì cách nó hỏi tay cầm (xem proxy_input_state) */
    bool needs_mask = dlsym(core, "retro_run") != NULL && is_pcsx2;
    if (set_java_vm == NULL && !needs_mask) {
        dlclose(core);
        return JNI_FALSE;
    }
    if (set_java_vm != NULL) set_java_vm(vm);
    /* Không đóng handle: core phải ở lại trong bộ nhớ suốt đời tiến trình */
    g_core = core;
    g_frontend_video = NULL;
    g_frontend_audio = NULL;
    g_core_run = NULL;
    g_frames = 0;
    g_sample_rate = 0;
    g_audio_frames = g_video_frames = 0;
    g_measure_start.tv_sec = 0;
    g_runs = 0;
    g_vm_pinned = needs_mask;   /* core PCSX2 không có luồng "PS2VM Thread" để tìm */
    g_pin_core_threads = needs_mask;
    LOGI(set_java_vm != NULL ? "Da trao JavaVM cho core, chay qua lop boc GL" : "Core chay qua lop boc (mat na nut tay cam)");
    return JNI_TRUE;
}

/* ------------------------------------------------------------------ Cách ly trạng thái GL */

static const GLenum CAPS[] = { GL_SCISSOR_TEST, GL_BLEND, GL_CULL_FACE, GL_STENCIL_TEST, GL_DEPTH_TEST, GL_DITHER };
#define CAP_COUNT (sizeof(CAPS) / sizeof(CAPS[0]))

static void proxy_video_refresh(const void *data, unsigned width, unsigned height, size_t pitch)
{
    if (g_frontend_video == NULL) return;
    if (data != HW_FRAME_BUFFER_VALID) {
        g_frontend_video(data, width, height, pitch);
        return;
    }

    GLint vao, array_buffer, program, draw_fbo, read_fbo, active_texture, viewport[4];
    GLboolean color_mask[4], caps[CAP_COUNT];
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
    for (size_t i = 0; i < CAP_COUNT; i++) caps[i] = glIsEnabled(CAPS[i]);

    if (g_frames < 3) {
        LOGI("Khung hinh %u: %ux%u, vao=%d buffer=%d program=%d fbo=%d glError=0x%x",
             g_frames, width, height, vao, array_buffer, program, draw_fbo, glGetError());
    }
    g_frames++;
    g_video_frames++;

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(0);
    for (size_t i = 0; i < CAP_COUNT; i++) glDisable(CAPS[i]);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glActiveTexture(GL_TEXTURE0);

    g_frontend_video(data, width, height, pitch);

    for (size_t i = 0; i < CAP_COUNT; i++) {
        if (caps[i]) glEnable(CAPS[i]); else glDisable(CAPS[i]);
    }
    glColorMask(color_mask[0], color_mask[1], color_mask[2], color_mask[3]);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)draw_fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read_fbo);
    glUseProgram((GLuint)program);
    glBindVertexArray((GLuint)vao);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)array_buffer);
    glActiveTexture((GLenum)active_texture);
}

/* ------------------------------------------------------------------ Các hàm libretro chuyển tiếp sang core thật */

struct retro_system_info;
struct retro_game_info;

EXPORT void retro_set_video_refresh(video_refresh_t cb)
{
    g_frontend_video = cb;
    void (*f)(video_refresh_t) = (void (*)(video_refresh_t))sym("retro_set_video_refresh");
    if (f) f(proxy_video_refresh);
}

/* ------------------------------------------------------------------ Luồng giả lập và đo tốc độ */

/*
 * Luồng giả lập của Play! ("PS2VM Thread") là chỗ nghẽn trên điện thoại: nó chạy kín một nhân CPU. Ghim nó vào các nhân
 * mạnh nhất của máy (big.LITTLE) và nâng độ ưu tiên, để bộ lập lịch không đẩy nó sang nhân tiết kiệm điện hay chen
 * luồng khác vào. Tắt bằng biến môi trường GAMECENTER_PIN_VM=0.
 */
/* Các nhân mạnh của máy (mọi nhân có tần số tối đa cao hơn cụm chậm nhất). Trả về số nhân, 0 nếu máy không chia nhân lớn / nhỏ hoặc đã tắt
 * việc ghim bằng biến môi trường GAMECENTER_PIN_VM=0. */
static int big_cores(cpu_set_t *big)
{
    const char *toggle = getenv("GAMECENTER_PIN_VM");
    if (toggle != NULL && toggle[0] == '0') return 0;

    long best = 0, worst = 0, freq[64] = {0};
    int cpus = 0;
    for (; cpus < 64; cpus++) {
        char path[96];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpus);
        FILE *f = fopen(path, "r");
        if (f == NULL) break;
        if (fscanf(f, "%ld", &freq[cpus]) != 1) freq[cpus] = 0;
        fclose(f);
        if (freq[cpus] > best) best = freq[cpus];
        if (freq[cpus] > 0 && (worst == 0 || freq[cpus] < worst)) worst = freq[cpus];
    }
    /* Mọi nhân trừ cụm chậm nhất: chip ba cụm (ví dụ Snapdragon 8 Gen 2: 3 nhỏ + 4 vừa + 1 lớn) chỉ có một nhân nhanh
     * nhất, ghim cả năm luồng của core vào một nhân đó thì hỏng */
    CPU_ZERO(big);
    int count = 0;
    for (int i = 0; i < cpus; i++) if (freq[i] > worst) { CPU_SET(i, big); count++; }
    return (count == 0 || count == cpus) ? 0 : count;
}

/*
 * LRPS2 chia việc cho vài luồng (EE, GS, các luồng dựng hình phần mềm) và không luồng nào chạy kín một nhân, nên bộ lập
 * lịch hay đẩy chúng sang nhân tiết kiệm điện. Đo trên Galaxy Note 9: ghim cả nhóm vào 4 nhân mạnh thì phim mở đầu từ
 * khoảng 20 lên 33-35 khung hình/giây.
 *
 * Luồng của core do luồng GL của frontend tạo ra (trong retro_load_game và các retro_run đầu) nên mang cùng tên với nó.
 * Ghim luồng đang gọi để luồng tạo sau thừa hưởng, rồi ghim luôn mọi luồng cùng tên đã có sẵn. Gọi ở retro_load_game và
 * vài lần trong những retro_run đầu tiên (frontend gọi retro_init từ một luồng khác, ghim ở đó không tới được core).
 *
 * Đã thử trên Note 9 mà bỏ (29/11/2026): (1) chạy thêm một retro_run của core trong cùng lần gọi khi game trễ: tốc độ
 * game không tăng, chỉ số khung hình hiển thị giảm; (2) một luồng SCHED_IDLE quay vòng để bộ điều tốc giữ xung nhịp cao:
 * xung nhịp vẫn bị giới hạn nhiệt ở 1,17 GHz và phim mở đầu tụt từ 100% xuống khoảng 82%.
 */
static void pin_core_threads(void)
{
    cpu_set_t big;
    int count = big_cores(&big);
    if (count == 0) return;
    int pinned = sched_setaffinity(0, sizeof(big), &big) == 0 ? 1 : 0;

    char path[96], self[32] = {0}, name[32];
    snprintf(path, sizeof(path), "/proc/self/task/%d/comm", (int)gettid());
    FILE *f = fopen(path, "r");
    if (f != NULL) {
        if (fgets(self, sizeof(self), f) == NULL) self[0] = 0;
        fclose(f);
    }
    DIR *dir = self[0] ? opendir("/proc/self/task") : NULL;
    struct dirent *entry;
    while (dir != NULL && (entry = readdir(dir)) != NULL) {
        int tid = atoi(entry->d_name);
        if (tid <= 0 || tid == (int)gettid()) continue;
        snprintf(path, sizeof(path), "/proc/self/task/%s/comm", entry->d_name);
        f = fopen(path, "r");
        if (f == NULL) continue;
        name[0] = 0;
        if (fgets(name, sizeof(name), f) != NULL && strcmp(name, self) == 0 &&
            sched_setaffinity(tid, sizeof(big), &big) == 0) pinned++;
        fclose(f);
    }
    if (dir != NULL) closedir(dir);
    LOGI("Ghim %d luong cua core vao %d nhan manh", pinned, count);
}

static void pin_vm_thread(void)
{
    cpu_set_t big;
    int count = big_cores(&big);
    if (count == 0) { g_vm_pinned = true; return; }

    DIR *dir = opendir("/proc/self/task");
    if (dir == NULL) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char path[96], name[32] = {0};
        snprintf(path, sizeof(path), "/proc/self/task/%s/comm", entry->d_name);
        FILE *f = fopen(path, "r");
        if (f == NULL) continue;
        if (fgets(name, sizeof(name), f) != NULL && strncmp(name, "PS2VM Thread", 12) == 0) {
            int tid = atoi(entry->d_name);
            int affinity = sched_setaffinity(tid, sizeof(big), &big);
            int priority = setpriority(PRIO_PROCESS, (id_t)tid, -16);
            LOGI("Ghim luong PS2VM (tid %d) vao %d nhan manh: affinity=%d priority=%d", tid, count, affinity, priority);
            g_vm_pinned = true;
        }
        fclose(f);
    }
    closedir(dir);
}

static size_t proxy_audio_batch(const int16_t *data, size_t frames)
{
    g_audio_frames += frames;
    return g_frontend_audio != NULL ? g_frontend_audio(data, frames) : frames;
}

EXPORT void retro_set_audio_sample_batch(audio_batch_t cb)
{
    g_frontend_audio = cb;
    void (*f)(audio_batch_t) = (void (*)(audio_batch_t))sym("retro_set_audio_sample_batch");
    if (f) f(proxy_audio_batch);
}

/* Các trường đầu của retro_system_av_info (libretro.h): geometry (4 unsigned + float) rồi timing (fps, sample_rate) */
struct av_info_head { unsigned base_w, base_h, max_w, max_h; float aspect; double fps, sample_rate; };

EXPORT void retro_get_system_av_info(struct retro_system_av_info *info)
{
    void (*f)(struct retro_system_av_info *) = (void (*)(struct retro_system_av_info *))sym("retro_get_system_av_info");
    if (f == NULL) return;
    f(info);
    g_sample_rate = ((const struct av_info_head *)info)->sample_rate;
}

EXPORT void retro_run(void)
{
    if (g_core_run == NULL) g_core_run = (void (*)(void))sym("retro_run");
    if (g_core_run == NULL) return;
    g_core_run();
    /* Core tạo luồng dần trong những khung hình đầu (luồng EE, các luồng dựng hình): ghim lại vài lần */
    if (g_pin_core_threads && g_runs < 600 && (g_runs == 2 || g_runs == 60 || g_runs == 599)) pin_core_threads();
    g_runs++;

    if (!g_vm_pinned && g_frames > 0) pin_vm_thread();

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (g_measure_start.tv_sec == 0) { g_measure_start = now; g_audio_frames = g_video_frames = 0; return; }
    double elapsed = (double)(now.tv_sec - g_measure_start.tv_sec) + (double)(now.tv_nsec - g_measure_start.tv_nsec) / 1e9;
    if (elapsed >= 5.0) {
        if (g_sample_rate > 0)
            LOGI("SPEED %.0f%% (hinh %.1f/giay)", 100.0 * (double)g_audio_frames / elapsed / g_sample_rate, (double)g_video_frames / elapsed);
        g_measure_start = now;
        g_audio_frames = g_video_frames = 0;
    }
}

FORWARD_VOID(retro_set_environment, (void *cb), (cb))
FORWARD_VOID(retro_set_audio_sample, (void *cb), (cb))
FORWARD_VOID(retro_set_input_poll, (void *cb), (cb))

/* ------------------------------------------------------------------ Tay cầm */

/*
 * LRPS2 chỉ hỏi các nút bằng một lần gọi lấy mặt nạ bit (RETRO_DEVICE_ID_JOYPAD_MASK), kể cả khi frontend chưa báo là
 * hỗ trợ. LibretroDroid không trả lời kiểu hỏi đó (luôn 0) nên game không nhận nút nào. Lớp bọc gom mặt nạ từ 16 lần
 * hỏi từng nút; mọi kiểu hỏi khác chuyển thẳng.
 */
#define DEVICE_JOYPAD 1
#define JOYPAD_MASK_ID 256
typedef int16_t (*input_state_t)(unsigned port, unsigned device, unsigned index, unsigned id);
static input_state_t g_frontend_input;

static int16_t proxy_input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (g_frontend_input == NULL) return 0;
    if (device != DEVICE_JOYPAD || id != JOYPAD_MASK_ID) return g_frontend_input(port, device, index, id);
    unsigned mask = 0;
    for (unsigned button = 0; button < 16; button++)
        if (g_frontend_input(port, device, index, button)) mask |= 1u << button;
    return (int16_t)mask;
}

EXPORT void retro_set_input_state(input_state_t cb)
{
    g_frontend_input = cb;
    void (*f)(input_state_t) = (void (*)(input_state_t))sym("retro_set_input_state");
    if (f) f(proxy_input_state);
}

EXPORT void retro_init(void)
{
    void (*f)(void) = (void (*)(void))sym("retro_init");
    if (f) f();
}
FORWARD_VOID(retro_deinit, (void), ())
FORWARD(unsigned, retro_api_version, (void), (), 1)
FORWARD_VOID(retro_get_system_info, (struct retro_system_info *info), (info))
FORWARD_VOID(retro_set_controller_port_device, (unsigned port, unsigned device), (port, device))
FORWARD_VOID(retro_reset, (void), ())
FORWARD(size_t, retro_serialize_size, (void), (), 0)
FORWARD(bool, retro_serialize, (void *data, size_t size), (data, size), false)
FORWARD(bool, retro_unserialize, (const void *data, size_t size), (data, size), false)
FORWARD_VOID(retro_cheat_reset, (void), ())
FORWARD_VOID(retro_cheat_set, (unsigned index, bool enabled, const char *code), (index, enabled, code))
EXPORT bool retro_load_game(const struct retro_game_info *game)
{
    if (g_pin_core_threads) pin_core_threads();
    bool (*f)(const struct retro_game_info *) = (bool (*)(const struct retro_game_info *))sym("retro_load_game");
    return f ? f(game) : false;
}
FORWARD(bool, retro_load_game_special, (unsigned type, const struct retro_game_info *info, size_t num), (type, info, num), false)
FORWARD_VOID(retro_unload_game, (void), ())
FORWARD(unsigned, retro_get_region, (void), (), 0)
FORWARD(void *, retro_get_memory_data, (unsigned id), (id), NULL)
FORWARD(size_t, retro_get_memory_size, (unsigned id), (id), 0)
