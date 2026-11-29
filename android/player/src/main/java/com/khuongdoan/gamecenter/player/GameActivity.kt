package com.khuongdoan.gamecenter.player

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.res.Configuration
import android.opengl.GLSurfaceView
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.lifecycleScope
import com.swordfish.libretrodroid.GLRetroView
import com.swordfish.libretrodroid.GLRetroViewData
import com.swordfish.libretrodroid.LibretroDroid
import com.swordfish.libretrodroid.ShaderConfig
import com.swordfish.libretrodroid.Variable
import kotlinx.coroutines.launch
import java.io.File

/**
 * Màn hình chơi game: chạy một core libretro (file .so trong APK) bằng LibretroDroid.
 *
 * Game Center (phần .NET) quyết định mọi thứ về file: core nào, game nào, save nằm ở đâu, có nạp chỗ đang chơi
 * không. Activity này chỉ chạy game, ghi save trong game (.srm) định kỳ và chụp lại chỗ đang chơi khi thoát.
 * Thoát game phải bấm 2 lần (Back, hoặc START + SELECT trên tay cầm) như bản máy tính.
 */
class GameActivity : ComponentActivity() {

    companion object {
        private const val TAG = "GameCenterPlayer"

        const val EXTRA_CORE = "core"                 // đường dẫn file core (.so)
        const val EXTRA_GAME = "game"                 // đường dẫn file game
        const val EXTRA_SYSTEM_DIR = "systemDir"      // thư mục BIOS
        const val EXTRA_SAVES_DIR = "savesDir"        // thư mục core tự ghi file (thẻ nhớ PS2...)
        const val EXTRA_SRAM_FILE = "sramFile"        // save trong game: <tên game>.srm
        const val EXTRA_STATE_FILE = "stateFile"      // chỗ đang chơi: <tên game>.state.auto
        const val EXTRA_DISC_FILE = "discFile"        // game nhiều đĩa: file ghi số thứ tự đĩa đang dùng (0 là đĩa 1)
        const val EXTRA_LOAD_STATE = "loadState"      // true: "Chơi tiếp" từ stateFile
        const val EXTRA_SAVE_STATE_ON_EXIT = "saveStateOnExit"
        const val EXTRA_VARIABLES = "variables"       // tùy chọn core, mỗi phần tử "khóa=giá trị"
        const val EXTRA_ENV = "env"                   // biến môi trường cho core, mỗi phần tử "TÊN=giá trị"
        const val EXTRA_ANALOG = "analog"             // true: hiện cần analog ảo (PS2, PSP)
        const val EXTRA_SHADER = "shader"             // cách phóng hình lên màn hình: sharp, lcd, crt (mặc định: làm mịn)
        const val EXTRA_PAD_LAYOUT = "padLayout"      // bộ nút cảm ứng theo hệ máy: two, sms, snes, gba, md, psp, arcade
        const val EXTRA_PS_SYMBOLS = "psSymbols"      // true: 4 nút bấm vẽ tam giác, vuông, tròn, chéo (PS1, PS2, PSP)
        const val EXTRA_TEXT_EXIT_AGAIN = "textExitAgain"
        const val EXTRA_TEXT_LOADING = "textLoading"
        const val EXTRA_TITLE = "title"                       // tên game, làm tiêu đề menu
        const val EXTRA_TEXT_MENU_CONTINUE = "textMenuContinue"
        const val EXTRA_TEXT_MENU_DISC = "textMenuDisc"
        const val EXTRA_TEXT_MENU_EXIT = "textMenuExit"
        const val EXTRA_TEXT_DISC = "textDisc"                // "Đĩa {0}"
        const val EXTRA_TEXT_POWER_SAVE = "textPowerSave"     // có: đang tiết kiệm pin, báo một lần khi game bắt đầu
        const val EXTRA_TEXT_HOT = "textHot"                  // báo khi máy quá nóng và tốc độ được trả về ×1

        /** Kết quả trả về khi core hoặc game không mở được; mã lỗi LibretroDroid nằm trong [EXTRA_ERROR]. */
        const val RESULT_ERROR = Activity.RESULT_FIRST_USER
        const val EXTRA_ERROR = "error"

        private const val SRAM_INTERVAL_MS = 10_000L
        private const val EXIT_CONFIRM_MS = 3_000L
        private const val MAX_SPEED = 3
        private const val FPS_LOG_MS = 5_000L
    }

    private lateinit var retroView: GLRetroView
    private lateinit var touchPad: TouchPadView
    private var loading: TextView? = null
    private val handler = Handler(Looper.getMainLooper())

    private var sramFile: File? = null
    private var stateFile: File? = null
    private var discFile: File? = null
    private var lastSram: ByteArray? = null
    private var gameStarted = false
    private var frames = 0
    private var framesSince = 0L
    private var pendingLoadState = false
    private var exiting = false
    private var lastExitPress = 0L
    private var startDown = false
    private var selectDown = false
    private var thumbLDown = false
    private var thumbRDown = false
    private var menu: AlertDialog? = null
    private var speed = 1          // tốc độ game người chơi chọn (1, 2, 3)
    private var pauseDepth = 0     // số hộp thoại đang mở; lớn hơn 0 thì game đang dừng
    private var warnedHot = false
    private var thermalListener: Any? = null   // PowerManager.OnThermalStatusChangedListener (Android 10+)

    private val sramTick = object : Runnable {
        override fun run() {
            saveSram()
            handler.postDelayed(this, SRAM_INTERVAL_MS)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val core = intent.getStringExtra(EXTRA_CORE)
        val game = intent.getStringExtra(EXTRA_GAME)
        if (core == null || game == null) {
            finishWithError(GLRetroView.ERROR_GENERIC)
            return
        }
        sramFile = intent.getStringExtra(EXTRA_SRAM_FILE)?.let(::File)
        stateFile = intent.getStringExtra(EXTRA_STATE_FILE)?.let(::File)
        discFile = intent.getStringExtra(EXTRA_DISC_FILE)?.let(::File)
        pendingLoadState = intent.getBooleanExtra(EXTRA_LOAD_STATE, false) && stateFile?.isFile == true

        // Một số core đọc đường dẫn từ biến môi trường thay vì hỏi frontend (Play! ghi dữ liệu vào $EXTERNAL_STORAGE,
        // mặc định là gốc bộ nhớ chung, nơi app không được ghi). Chỉ đổi trong tiến trình của app.
        for (pair in intent.getStringArrayExtra(EXTRA_ENV).orEmpty()) {
            val parts = pair.split('=', limit = 2)
            if (parts.size == 2) android.system.Os.setenv(parts[0], parts[1], true)
        }

        // Core cần xử lý riêng (Play!) chạy qua lớp bọc trong libgcplayer.so; core khác nạp thẳng
        val useProxy = try { CoreHooks.prepare(core) } catch (e: Throwable) {
            Log.w(TAG, "Không chạy được CoreHooks", e)
            false
        }

        val data = GLRetroViewData(this).apply {
            coreFilePath = if (useProxy) CoreHooks.proxyPath(applicationInfo.nativeLibraryDir) else core
            gameFilePath = game
            intent.getStringExtra(EXTRA_SYSTEM_DIR)?.let { systemDirectory = it }
            intent.getStringExtra(EXTRA_SAVES_DIR)?.let { savesDirectory = it }
            variables = intent.getStringArrayExtra(EXTRA_VARIABLES).orEmpty()
                .mapNotNull { it.split('=', limit = 2).takeIf { p -> p.size == 2 } }
                .map { Variable(it[0], it[1]) }
                .toTypedArray()
            saveRAMState = sramFile?.takeIf { it.isFile }?.readBytes()
            rumbleEventsEnabled = false
            shader = when (intent.getStringExtra(EXTRA_SHADER)) {
                "sharp" -> ShaderConfig.Sharp
                "lcd" -> ShaderConfig.LCD
                "crt" -> ShaderConfig.CRT
                else -> ShaderConfig.Default
            }
        }
        lastSram = data.saveRAMState

        retroView = GLRetroView(this, data).apply {
            isFocusable = true
            isFocusableInTouchMode = true
        }
        lifecycle.addObserver(retroView)

        touchPad = TouchPadView(
            this,
            analog = intent.getBooleanExtra(EXTRA_ANALOG, false),
            psSymbols = intent.getBooleanExtra(EXTRA_PS_SYMBOLS, false),
            layout = intent.getStringExtra(EXTRA_PAD_LAYOUT) ?: "",
            onKey = { keyCode, down ->
                when (keyCode) {
                    KeyEvent.KEYCODE_MENU -> if (down) showMenu()
                    KeyEvent.KEYCODE_MEDIA_FAST_FORWARD -> if (down) nextSpeed()
                    else -> retroView.sendKeyEvent(if (down) KeyEvent.ACTION_DOWN else KeyEvent.ACTION_UP, keyCode)
                }
            },
            onAnalog = { x, y -> retroView.sendMotionEvent(GLRetroView.MOTION_SOURCE_ANALOG_LEFT, x, y) },
        )
        // Đã cắm tay cầm thì không cần nút cảm ứng
        touchPad.visibility = if (hasGamepad()) View.GONE else View.VISIBLE

        loading = TextView(this).apply {
            text = intent.getStringExtra(EXTRA_TEXT_LOADING) ?: "Đang mở game…"
            textSize = 24f
            setTextColor(0xFFFFFFFF.toInt())
        }
        setContentView(FrameLayout(this).apply {
            setBackgroundColor(0xFF000000.toInt())
            addView(retroView, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
            addView(touchPad, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
            // Game nặng (PS1, PS2, PSP) mất vài giây mới có hình: báo đang mở để người chơi không tưởng máy treo
            loading?.let { addView(it, FrameLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT, Gravity.CENTER)) }
        })
        retroView.requestFocus()
        hideSystemBars()
        applyOrientation(resources.configuration)
        preferGameRefreshRate()

        lifecycleScope.launch {
            retroView.getGLRetroEvents().collect { event ->
                if (event is GLRetroView.GLRetroEvents.FrameRendered) {
                    if (!gameStarted) onGameStarted()
                    countFrame()
                }
            }
        }
        lifecycleScope.launch {
            retroView.getGLRetroErrors().collect { code ->
                Log.e(TAG, "LibretroDroid báo lỗi $code")
                finishWithError(code)
            }
        }

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() = requestExit()
        })
    }

    /** Khung hình đầu tiên đã vẽ: core và game đã sẵn sàng, giờ mới nạp được chỗ đang chơi. */
    private fun onGameStarted() {
        gameStarted = true
        loading?.let { (it.parent as? ViewGroup)?.removeView(it) }
        loading = null
        intent.getStringExtra(EXTRA_TEXT_POWER_SAVE)?.let { Toast.makeText(this, it, Toast.LENGTH_LONG).show() }
        restoreDisc()
        if (pendingLoadState) {
            pendingLoadState = false
            try {
                val ok = retroView.unserializeState(stateFile!!.readBytes())
                Log.i(TAG, "Nạp chỗ đang chơi: $ok")
            } catch (e: Exception) {
                Log.e(TAG, "Không nạp được chỗ đang chơi", e)
            }
        }
        handler.postDelayed(sramTick, SRAM_INTERVAL_MS)
    }

    /** Nút tốc độ trên màn hình: mỗi lần chạm tăng một bậc ×1, ×2, ×3 rồi quay lại ×1. */
    private fun nextSpeed() {
        if (!gameStarted) return
        speed = if (speed >= MAX_SPEED) 1 else speed + 1
        retroView.frameSpeed = speed
        touchPad.speed = speed
    }

    /**
     * Ghi số khung hình mỗi giây vào log (5 giây một lần) để đo tốc độ giả lập khi chỉnh tùy chọn core:
     * LibretroDroid chạy core một lần cho mỗi khung hình vẽ ra, nên máy không kéo nổi thì con số này tụt dưới 60.
     */
    private fun countFrame() {
        val now = SystemClock.elapsedRealtime()
        if (framesSince == 0L) { framesSince = now; frames = 0; return }
        frames++
        val elapsed = now - framesSince
        if (elapsed >= FPS_LOG_MS) {
            if (pauseDepth == 0) Log.i(TAG, "FPS %.1f (tốc độ ×%d)".format(frames * 1000.0 / elapsed, speed))
            framesSince = now
            frames = 0
        }
    }

    // ---------------------------------------------------------------- Save

    /** Ghi save trong game (SRAM, thẻ nhớ PS1) nếu có thay đổi. Ghi ra file tạm rồi đổi tên để không hỏng file khi bị tắt ngang. */
    private fun saveSram() {
        val file = sramFile ?: return
        if (!gameStarted) return
        try {
            val bytes = retroView.serializeSRAM()
            if (bytes.isEmpty() || bytes.contentEquals(lastSram)) return
            writeAtomic(file, bytes)
            lastSram = bytes
        } catch (e: Exception) {
            Log.e(TAG, "Không ghi được save ${file.name}", e)
        }
    }

    private fun saveState() {
        val file = stateFile ?: return
        if (!gameStarted) return
        try {
            val bytes = retroView.serializeState()
            if (bytes.isNotEmpty()) writeAtomic(file, bytes)
        } catch (e: Exception) {
            Log.e(TAG, "Không chụp được chỗ đang chơi", e)
        }
    }

    private fun writeAtomic(file: File, bytes: ByteArray) {
        file.parentFile?.mkdirs()
        val tmp = File(file.path + ".tmp")
        tmp.writeBytes(bytes)
        if (!tmp.renameTo(file)) {
            file.delete()
            if (!tmp.renameTo(file)) throw java.io.IOException("Không đổi tên được ${tmp.name}")
        }
    }

    // ---------------------------------------------------------------- Menu trong game

    /**
     * Menu khi đang chơi: chơi tiếp, đổi đĩa (game nhiều đĩa), thoát game. Mở bằng nút menu (ba gạch) trên màn hình,
     * hoặc bấm lún cùng lúc 2 cần analog (L3 + R3) / nút giữa của tay cầm.
     */
    private fun showMenu() {
        if (exiting || !gameStarted || menu?.isShowing == true) return
        val disks = try { retroView.getAvailableDisks() } catch (e: Exception) { 0 }
        val labels = ArrayList<String>()
        val actions = ArrayList<() -> Unit>()
        labels += text(EXTRA_TEXT_MENU_CONTINUE, "Chơi tiếp"); actions += {}
        if (disks > 1) {
            labels += text(EXTRA_TEXT_MENU_DISC, "Đổi đĩa"); actions += { showDiscMenu(disks) }
        }
        labels += text(EXTRA_TEXT_MENU_EXIT, "Thoát game"); actions += { exitGame() }
        menu = showGameDialog(
            AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(intent.getStringExtra(EXTRA_TITLE))
                .setItems(labels.toTypedArray()) { _, which -> actions[which]() }
        )
    }

    private fun showDiscMenu(disks: Int) {
        val current = try { retroView.getCurrentDisk() } catch (e: Exception) { -1 }
        val pattern = text(EXTRA_TEXT_DISC, "Đĩa {0}")
        val labels = Array(disks) { i -> pattern.replace("{0}", (i + 1).toString()) + if (i == current) "  ✓" else "" }
        val builder = AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle(text(EXTRA_TEXT_MENU_DISC, "Đổi đĩa"))
            .setItems(labels) { _, which ->
                if (which != current) {
                    try {
                        retroView.changeDisk(which)
                        rememberDisc(which)
                        Log.i(TAG, "Đổi sang đĩa ${which + 1}/$disks")
                    } catch (e: Exception) {
                        Log.e(TAG, "Không đổi được đĩa", e)
                    }
                }
            }
        menu = showGameDialog(builder)
    }

    /**
     * Hiện hộp thoại trong lúc chơi: game dừng lại cho tới khi hộp thoại đóng (người chơi không bị mất mạng trong lúc
     * đọc menu), và thanh điều hướng của máy không bật lên che mất một phần màn hình.
     */
    private fun showGameDialog(builder: AlertDialog.Builder): AlertDialog {
        if (pauseDepth++ == 0) setPaused(true)
        val dialog = builder.setOnDismissListener {
            if (--pauseDepth <= 0) { pauseDepth = 0; setPaused(false) }
            hideSystemBars()
            retroView.requestFocus()
        }.create()
        // Cửa sổ không nhận tiêu điểm trong lúc hiện ra thì Android không bật lại thanh hệ thống; hiện xong mới cho nhận
        dialog.window?.setFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE, WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
        dialog.show()
        dialog.window?.let { w ->
            WindowInsetsControllerCompat(w, w.decorView).apply {
                hide(WindowInsetsCompat.Type.systemBars())
                systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
            w.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
        }
        return dialog
    }

    private fun text(extra: String, fallback: String) = intent.getStringExtra(extra) ?: fallback

    /**
     * Dừng / chạy tiếp game khi mở / đóng menu. Lúc dừng không chỉ đứng hình: thôi vẽ lại 60 lần mỗi giây cùng một
     * hình, tắt luồng âm thanh, và cho màn hình tự tắt theo hẹn giờ của máy (mở menu rồi bỏ đi không làm cạn pin).
     * Các lệnh gửi vào core (chụp chỗ đang chơi, đổi đĩa) vẫn chạy được vì luồng vẽ chỉ ngủ chứ không bị dừng.
     */
    private fun setPaused(paused: Boolean) {
        retroView.frameSpeed = if (paused) 0 else speed
        retroView.renderMode = if (paused) GLSurfaceView.RENDERMODE_WHEN_DIRTY else GLSurfaceView.RENDERMODE_CONTINUOUSLY
        try { if (paused) LibretroDroid.pause() else LibretroDroid.resume() } catch (e: Throwable) { Log.w(TAG, "Không dừng được âm thanh", e) }
        retroView.keepScreenOn = !paused
    }

    /**
     * Game nhiều đĩa: mở lại đúng đĩa đang chơi dở lần trước (như bản máy tính), thay vì luôn bắt đầu ở đĩa 1 rồi bắt
     * người chơi tự đổi. Phải làm trước khi nạp "chỗ đang chơi": chỗ đó được chụp lúc đĩa này đang nằm trong máy.
     */
    private fun restoreDisc() {
        val file = discFile?.takeIf { it.isFile } ?: return
        try {
            val index = file.readText().trim().toIntOrNull() ?: return
            if (index <= 0 || index >= retroView.getAvailableDisks() || index == retroView.getCurrentDisk()) return
            retroView.changeDisk(index)
            Log.i(TAG, "Mở lại ở đĩa ${index + 1}")
        } catch (e: Exception) {
            Log.e(TAG, "Không mở lại được đĩa lần trước", e)
        }
    }

    /** Ghi ngay khi đổi đĩa (không đợi lúc thoát): app có thể bị Android tắt bất cứ lúc nào. */
    private fun rememberDisc(index: Int) {
        val file = discFile ?: return
        try { writeAtomic(file, index.toString().toByteArray()) } catch (e: Exception) { Log.e(TAG, "Không ghi được đĩa đang dùng", e) }
    }

    // ---------------------------------------------------------------- Thoát game

    /** Lần đầu chỉ hiện "Nhấn lại để thoát...", lần thứ hai trong 3 giây mới thoát. */
    private fun requestExit() {
        val now = SystemClock.elapsedRealtime()
        if (now - lastExitPress > EXIT_CONFIRM_MS) {
            lastExitPress = now
            val text = intent.getStringExtra(EXTRA_TEXT_EXIT_AGAIN) ?: "Nhấn lại để thoát..."
            Toast.makeText(this, text, Toast.LENGTH_SHORT).show()
            return
        }
        exitGame()
    }

    private fun exitGame() {
        if (exiting) return
        exiting = true
        handler.removeCallbacks(sramTick)
        saveSram()
        if (intent.getBooleanExtra(EXTRA_SAVE_STATE_ON_EXIT, false)) saveState()
        setResult(RESULT_OK)
        finish()
    }

    private fun finishWithError(code: Int) {
        if (exiting) return
        exiting = true
        handler.removeCallbacks(sramTick)
        setResult(RESULT_ERROR, Intent().putExtra(EXTRA_ERROR, code))
        finish()
    }

    override fun onPause() {
        // App bị đưa xuống nền (có cuộc gọi, bấm Home): ghi save ngay, Android có thể tắt app bất cứ lúc nào
        if (!exiting) saveSram()
        stopThermalWatch()
        super.onPause()
    }

    override fun onResume() {
        super.onResume()
        startThermalWatch()
        // LibretroDroid tự chạy lại game khi app trở lại; nếu menu vẫn đang mở thì giữ game dừng như trước
        if (pauseDepth > 0) handler.post { if (pauseDepth > 0) setPaused(true) }
    }

    // ---------------------------------------------------------------- Pin và nhiệt

    /**
     * Màn hình 90 / 120 / 144 Hz: game cổ điển chỉ có 50–60 hình mỗi giây, quét màn hình nhanh hơn chỉ tốn pin. Xin
     * máy chạy chế độ 60 Hz (cùng độ phân giải) trong lúc chơi; máy chỉ có 60 Hz thì không đổi gì.
     */
    private fun preferGameRefreshRate() {
        try {
            @Suppress("DEPRECATION")
            val display = (if (Build.VERSION.SDK_INT >= 30) display else windowManager.defaultDisplay) ?: return
            val current = display.mode
            val best = display.supportedModes
                .filter { it.physicalWidth == current.physicalWidth && it.physicalHeight == current.physicalHeight && it.refreshRate >= 59f }
                .minByOrNull { it.refreshRate } ?: return
            if (best.modeId != current.modeId) {
                window.attributes = window.attributes.apply { preferredDisplayModeId = best.modeId }
                Log.i(TAG, "Màn hình ${current.refreshRate} Hz → ${best.refreshRate} Hz khi chơi")
            }
        } catch (e: Exception) {
            Log.w(TAG, "Không đổi được tần số quét màn hình", e)
        }
    }

    /**
     * Máy báo nóng ở mức nghiêm trọng (Android 10+): đang tua nhanh ×2 / ×3 thì trả về ×1 và báo một lần, để máy
     * không tự hạ xung nhịp làm game giật hay tắt ngang. Không đụng tới thiết lập của người chơi lúc máy mát.
     */
    private fun startThermalWatch() {
        if (Build.VERSION.SDK_INT < 29 || thermalListener != null) return
        val pm = getSystemService(PowerManager::class.java) ?: return
        val listener = PowerManager.OnThermalStatusChangedListener { status ->
            if (status >= PowerManager.THERMAL_STATUS_SEVERE) runOnUiThread { onOverheat(status) }
        }
        pm.addThermalStatusListener(listener)
        thermalListener = listener
    }

    private fun stopThermalWatch() {
        if (Build.VERSION.SDK_INT < 29) return
        val listener = thermalListener as? PowerManager.OnThermalStatusChangedListener ?: return
        getSystemService(PowerManager::class.java)?.removeThermalStatusListener(listener)
        thermalListener = null
    }

    private fun onOverheat(status: Int) {
        Log.w(TAG, "Máy nóng (mức $status), tốc độ ×$speed")
        if (speed == 1 || exiting) return
        speed = 1
        touchPad.speed = 1
        if (pauseDepth == 0) retroView.frameSpeed = 1
        if (!warnedHot) {
            warnedHot = true
            Toast.makeText(this, text(EXTRA_TEXT_HOT, "Máy đang nóng: đã trả tốc độ game về ×1"), Toast.LENGTH_LONG).show()
        }
    }

    override fun onDestroy() {
        menu?.dismiss()
        handler.removeCallbacks(sramTick)
        super.onDestroy()
    }

    // ---------------------------------------------------------------- Tay cầm

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (isGamepadEvent(event.source)) touchPad.visibility = View.GONE
        val down = event.action == KeyEvent.ACTION_DOWN
        when (event.keyCode) {
            KeyEvent.KEYCODE_BUTTON_START -> startDown = down
            KeyEvent.KEYCODE_BUTTON_SELECT -> selectDown = down
            KeyEvent.KEYCODE_BUTTON_THUMBL -> thumbLDown = down
            KeyEvent.KEYCODE_BUTTON_THUMBR -> thumbRDown = down
        }
        // Mở menu: L3 + R3 cùng lúc, hoặc nút giữa của tay cầm
        val thumbs = event.keyCode == KeyEvent.KEYCODE_BUTTON_THUMBL || event.keyCode == KeyEvent.KEYCODE_BUTTON_THUMBR
        if (down && event.repeatCount == 0 && (event.keyCode == KeyEvent.KEYCODE_BUTTON_MODE || thumbLDown && thumbRDown && thumbs)) {
            showMenu()
            return true
        }
        if (startDown && selectDown && event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0
            && (event.keyCode == KeyEvent.KEYCODE_BUTTON_START || event.keyCode == KeyEvent.KEYCODE_BUTTON_SELECT)
        ) {
            requestExit()
            return true
        }
        return super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if (isGamepadEvent(event.source)) touchPad.visibility = View.GONE
        return super.dispatchGenericMotionEvent(event)
    }

    private fun isGamepadEvent(source: Int) =
        source and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
            source and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK

    private fun hasGamepad() = InputDevice.getDeviceIds().any { id ->
        val device = InputDevice.getDevice(id)
        device != null && !device.isVirtual && isGamepadEvent(device.sources)
    }

    // ---------------------------------------------------------------- Hướng màn hình

    /**
     * Android 16 trở lên bỏ qua yêu cầu khóa ngang trên máy tính bảng, nên màn hình dọc vẫn phải dùng được:
     * hình game dồn lên cạnh trên, nút cảm ứng ở nửa dưới (TouchPadView tự xếp lại theo kích thước).
     */
    private fun applyOrientation(config: Configuration) {
        val portrait = config.orientation == Configuration.ORIENTATION_PORTRAIT
        // Dọc: vùng vẽ game là một ô vuông sát cạnh trên (rộng bằng màn hình); ngang: cả màn hình
        retroView.layoutParams = FrameLayout.LayoutParams(
            MATCH_PARENT,
            if (portrait) resources.displayMetrics.widthPixels else MATCH_PARENT,
            Gravity.TOP,
        )
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (::retroView.isInitialized) applyOrientation(newConfig)
    }

    // ---------------------------------------------------------------- Toàn màn hình

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) hideSystemBars()
    }

    private fun hideSystemBars() {
        WindowCompat.setDecorFitsSystemWindows(window, false)
        WindowInsetsControllerCompat(window, window.decorView).apply {
            hide(WindowInsetsCompat.Type.systemBars())
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }
    }
}
