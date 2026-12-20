package com.lluvc.app

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat

class MainActivity : AppCompatActivity() {

    companion object {
        const val ACTION_USB_PERMISSION = "com.lluvc.app.USB_PERMISSION"
        private const val REQ_NOTIFICATION = 100
        private const val REQ_CAMERA = 101

        @Volatile
        private var instance: MainActivity? = null

        /** 通知栏「停止」回调。 */
        fun requestStopAll() {
            instance?.runOnUiThread { instance?.stopEverything() }
        }
    }

    private lateinit var manager: ChannelManager
    private lateinit var http: HttpStreamController
    private lateinit var usbManager: UsbManager
    private lateinit var keeps: KeepAliveLocks

    private lateinit var channelHost: LinearLayout
    private lateinit var btnAddChannel: Button
    private lateinit var btnRefresh: Button
    private lateinit var txtBackend: TextView
    private lateinit var txtHttpStatus: TextView
    private lateinit var txtStatusBar: TextView
    private lateinit var txtUrlHint: TextView
    private lateinit var spinnerUrl: Spinner
    private lateinit var editPort: EditText
    private lateinit var chkAutoStart: CheckBox
    private lateinit var chkAutoLaunch: CheckBox
    private lateinit var chkKeepAlive: CheckBox

    private val cards = mutableListOf<ChannelCardBinder>()
    private val handler = Handler(Looper.getMainLooper())
    private var pendingDeviceTag: String? = null

    private val uiTick = object : Runnable {
        override fun run() {
            refreshDynamicState()
            handler.postDelayed(this, 200)
        }
    }

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                ACTION_USB_PERMISSION -> {
                    val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
                    val device: UsbDevice? = if (Build.VERSION.SDK_INT >= 33) {
                        intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
                    } else {
                        @Suppress("DEPRECATION")
                        intent.getParcelableExtra(UsbManager.EXTRA_DEVICE)
                    }
                    onUsbPermissionResult(device, granted)
                }
                UsbManager.ACTION_USB_DEVICE_ATTACHED -> reloadDevices()
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    val device: UsbDevice? = if (Build.VERSION.SDK_INT >= 33) {
                        intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
                    } else {
                        @Suppress("DEPRECATION")
                        intent.getParcelableExtra(UsbManager.EXTRA_DEVICE)
                    }
                    // 断开设备保留通道分配（与上游一致）
                    device?.let { manager.onDeviceDetached(it.deviceName) }
                    reloadDevices()
                }
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        instance = this
        usbManager = getSystemService(Context.USB_SERVICE) as UsbManager
        manager = ChannelManager(this)
        http = HttpStreamController(this)
        keeps = KeepAliveLocks(this)

        bindViews()
        registerReceivers()
        requestNotificationPermission()
        requestCameraPermissionIfNeeded()

        manager.onChanged = {
            runOnUiThread {
                refreshChannelList()
                refreshUrlList()
            }
        }

        // HTTP 服务开启（失败不影响采集）
        http.ensureStarted()
        editPort.setText(http.port.toString())

        reloadDevices()
        refreshHttpStatus()

        // 默认一路，其余按需要添加
        ensureCardCount(1)

        // 恢复上次的会话意图：勾了「后台继续」就重新持锁
        if (CaptureKeepAlive.wantStreaming(this)) keeps.acquire()
    }

    /**
     * 「打开应用后自动开始传画面」—— 对应上游 switchAutoStart。
     * 只要有一台已授权设备，就直接开流，不用再点按钮。
     */
    private fun maybeAutoStart() {
        if (!AutoStartPrefs.isEnabled(this)) return
        if (manager.activeChannelIndices().isNotEmpty() && anyChannelRunning()) return

        val devices = UvcDeviceFinder.findUvcDevices(this)
        if (devices.isEmpty()) return

        // 把已授权设备按顺序分配到通道，并开流
        var assigned = 0
        for (device in devices) {
            if (assigned >= ChannelManager.MAX_CHANNELS) break
            if (!usbManager.hasPermission(device)) continue

            val index = assigned
            if (index > 0) {
                // 需要先有卡片
                while (cards.size <= index && cards.size < ChannelManager.MAX_CHANNELS) {
                    if (!addChannelInternal()) break
                }
            }

            val err = manager.assignDevice(index, device)
            if (err != null) continue

            val startErr = manager.startChannel(index)
            if (startErr == null) {
                assigned++
                CaptureKeepAlive.setWantStreaming(this, true)
                keeps.acquire()
            }
        }

        if (assigned > 0) {
            CaptureService.start(this)
            manager.applyRouteTable()
            rebuildCards()
            txtStatusBar.text = "已自动开始 $assigned 路"
        }
    }

    override fun onResume() {
        super.onResume()
        instance = this
        handler.post(uiTick)
        reloadDevices()
    }

    override fun onPause() {
        super.onPause()
        handler.removeCallbacks(uiTick)
    }

    override fun onDestroy() {
        super.onDestroy()
        if (instance == this) instance = null
        try {
            unregisterReceiver(usbReceiver)
        } catch (_: Throwable) {
        }
        manager.stopAll()
        http.stop()
    }

    // ---------------- 视图 ----------------

    private fun bindViews() {
        channelHost = findViewById(R.id.channelHost)
        btnAddChannel = findViewById(R.id.btnAddChannel)
        btnRefresh = findViewById(R.id.btnRefresh)
        txtBackend = findViewById(R.id.txtBackend)
        txtHttpStatus = findViewById(R.id.txtHttpStatus)
        txtStatusBar = findViewById(R.id.txtStatusBar)
        txtUrlHint = findViewById(R.id.txtUrlHint)
        spinnerUrl = findViewById(R.id.spinnerUrl)
        editPort = findViewById(R.id.editPort)
        chkAutoStart = findViewById(R.id.chkAutoStart)
        chkAutoLaunch = findViewById(R.id.chkAutoLaunch)
        chkKeepAlive = findViewById(R.id.chkKeepAlive)

        btnAddChannel.setOnClickListener { addChannel() }
        btnRefresh.setOnClickListener { reloadDevices() }
        findViewById<Button>(R.id.btnApplyPort).setOnClickListener { applyPort() }

        bindBehaviorSwitches()

        spinnerUrl.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) {
                updateUrlHint()
            }

            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }
    }

    private fun registerReceivers() {
        val filter = IntentFilter().apply {
            addAction(ACTION_USB_PERMISSION)
            addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(usbReceiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            registerReceiver(usbReceiver, filter)
        }
    }

    /**
     * 三个行为开关 —— 对应上游 switchAutoStart / switchAutoLaunch / switchBattery。
     */
    private fun bindBehaviorSwitches() {
        chkAutoStart.isChecked = AutoStartPrefs.isEnabled(this)
        chkAutoStart.setOnCheckedChangeListener { _, checked ->
            AutoStartPrefs.setEnabled(this, checked)
        }

        chkAutoLaunch.isChecked = UsbAutoLaunch.isEnabled(this)
        chkAutoLaunch.setOnCheckedChangeListener { _, checked ->
            UsbAutoLaunch.setEnabled(this, checked)
        }

        chkKeepAlive.isChecked = CaptureKeepAlive.wantStreaming(this)
        chkKeepAlive.setOnCheckedChangeListener { _, checked ->
            CaptureKeepAlive.setWantStreaming(this, checked)
            if (checked) keeps.acquire() else if (!anyChannelRunning()) keeps.release()
        }
    }

    private fun anyChannelRunning(): Boolean =
        (0 until ChannelManager.MAX_CHANNELS).any { manager.slot(it).running }

    private fun requestNotificationPermission() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
        if (ContextCompat.checkSelfPermission(this, android.Manifest.permission.POST_NOTIFICATIONS)
            == PackageManager.PERMISSION_GRANTED
        ) return
        ActivityCompat.requestPermissions(
            this,
            arrayOf(android.Manifest.permission.POST_NOTIFICATIONS),
            REQ_NOTIFICATION
        )
    }

    /**
     * 部分头显（PICO 4 / Quest）会把 UVC 挂到系统相机服务，
     * 这种情况下需要相机权限；走 libusb 直连时用不到，被拒也无妨。
     */
    private fun requestCameraPermissionIfNeeded() {
        if (ContextCompat.checkSelfPermission(this, android.Manifest.permission.CAMERA)
            == PackageManager.PERMISSION_GRANTED
        ) return
        ActivityCompat.requestPermissions(
            this,
            arrayOf(android.Manifest.permission.CAMERA),
            REQ_CAMERA
        )
    }

    // ---------------- 设备 ----------------

    private fun reloadDevices() {
        val uvcDevices = UvcDeviceFinder.findUvcDevices(this)
        val totalUsb = UvcDeviceFinder.usbDeviceCount(this)

        txtBackend.text = when {
            uvcDevices.isNotEmpty() ->
                "已识别 ${uvcDevices.size} 台 UVC 摄像头"
            totalUsb > 0 ->
                getString(R.string.status_no_uvc_but_usb, totalUsb)
            else ->
                getString(R.string.status_no_device)
        }
        txtBackend.setTextColor(
            if (uvcDevices.isNotEmpty()) 0xFF9696A2.toInt() else 0xFFF06464.toInt()
        )

        cards.forEach { it.refreshDevices(uvcDevices) }

        txtStatusBar.text = if (uvcDevices.isEmpty())
            getString(R.string.status_no_device)
        else
            getString(R.string.status_uvc_listed, uvcDevices.joinToString("、") {
                UvcDeviceFinder.displayName(it)
            })

        // 设备到位后尝试自动开始（对齐上游 switchAutoStart）
        if (uvcDevices.isNotEmpty()) {
            handler.postDelayed({ maybeAutoStart() }, 400)
        }
    }

    private fun requestPermission(device: UsbDevice) {
        if (usbManager.hasPermission(device)) return
        pendingDeviceTag = device.deviceName
        val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            PendingIntent.FLAG_MUTABLE
        } else {
            0
        }
        val pi = PendingIntent.getBroadcast(
            this, 0,
            Intent(ACTION_USB_PERMISSION).setPackage(packageName),
            flags
        )
        usbManager.requestPermission(device, pi)
    }

    private fun onUsbPermissionResult(device: UsbDevice?, granted: Boolean) {
        if (device == null) return
        if (!granted) {
            txtStatusBar.text = getString(R.string.status_permission_denied)
            return
        }

        // 授权是把「用户刚选的设备」分给发起请求的通道
        val target = cards.firstOrNull { it.slot.device?.deviceName == device.deviceName }
            ?: cards.firstOrNull { it.slot.device == null }
        target?.let { card ->
            val err = manager.assignDevice(card.slot.index, device)
            if (err != null) {
                txtStatusBar.text = err
            } else {
                card.refreshFormats()
                card.refreshState()
            }
        }
        refreshUrlList()
    }

    // ---------------- 通道卡片 ----------------

    private fun ensureCardCount(count: Int) {
        val target = count.coerceIn(1, ChannelManager.MAX_CHANNELS)
        while (cards.size < target) {
            if (!addChannelInternal()) break
        }
    }

    private fun addChannel() {
        if (cards.size >= ChannelManager.MAX_CHANNELS) return
        addChannelInternal()
    }

    private fun addChannelInternal(): Boolean {
        if (cards.size >= ChannelManager.MAX_CHANNELS) {
            btnAddChannel.isEnabled = false
            return false
        }

        // 取第一个还没启用的槽位。不能用 cards.size —— 删除中间的通道后
        // 它会指向一个已经用过的槽位。
        val index = (0 until ChannelManager.MAX_CHANNELS)
            .firstOrNull { !manager.slot(it).enabled } ?: return false

        val view = LayoutInflater.from(this)
            .inflate(R.layout.item_channel, channelHost, false)

        val binder = ChannelCardBinder(index, view)
        cards.add(binder)
        channelHost.addView(view)

        // 标记通道已添加（地址列表按这个生成，与是否插了摄像头无关）
        manager.enableChannel(index)

        binder.bind()
        btnAddChannel.isEnabled = cards.size < ChannelManager.MAX_CHANNELS
        refreshUrlList()
        return true
    }

    private fun removeChannel(index: Int) {
        if (index <= 0) {
            Toast.makeText(this, "第一路是基础通道，不能删除", Toast.LENGTH_SHORT).show()
            return
        }

        AlertDialog.Builder(this)
            .setTitle(getString(R.string.confirm_remove, index + 1))
            .setMessage(getString(R.string.remove_explanation))
            .setPositiveButton(R.string.remove_channel) { _, _ ->
                manager.stopChannel(index)

                // 先记下后面还有哪些通道（用 enabled 判断，不看有没有分配设备），
                // 然后把它们整体前移一格，编号保持连续。
                val tail = mutableListOf<Int>()
                for (i in index + 1 until ChannelManager.MAX_CHANNELS) {
                    if (manager.slot(i).enabled) tail.add(i)
                }

                // 清掉被删的那一路
                manager.slot(index).clearAssignment()
                manager.slot(index).enabled = false

                // 依次把 tail 里的通道搬到 index 开始的槽位
                for (offset in tail.indices) {
                    val from = tail[offset]
                    val to = index + offset
                    if (from == to) continue

                    val src = manager.slot(from)
                    val dst = manager.slot(to)

                    dst.device = src.device
                    dst.deviceTag = src.deviceTag
                    dst.modes = src.modes
                    dst.selectedMode = src.selectedMode
                    dst.selectedFps = src.selectedFps
                    dst.status = src.status
                    dst.enabled = true

                    src.clearAssignment()
                    src.enabled = false
                }

                // 清掉 tail 占过但没被搬走（已经空出来）的槽位
                for (i in index + tail.size until ChannelManager.MAX_CHANNELS) {
                    if (manager.slot(i).enabled) {
                        manager.slot(i).clearAssignment()
                        manager.slot(i).enabled = false
                    }
                }

                // 给搬过来的通道重新建会话（native 通道号跟着槽位走）
                for (i in index until ChannelManager.MAX_CHANNELS) {
                    val cur = manager.slot(i)
                    if (!cur.enabled) continue
                    val device = cur.device ?: continue
                    val err = manager.assignDevice(i, device)
                    if (err == null && cur.selectedMode != null) {
                        manager.startChannel(i)
                    }
                }

                rebuildCards()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun rebuildCards() {
        cards.forEach { channelHost.removeView(it.view) }
        cards.clear()

        // 按「已添加的通道」重建，不要求分配了摄像头。
        // 不能走 addChannelInternal —— 它会去找「第一个未启用」的槽位，
        // 而这里要用的正是已经启用的那些。
        val enabled = manager.enabledChannelIndices()
        for (idx in enabled) {
            val view = LayoutInflater.from(this)
                .inflate(R.layout.item_channel, channelHost, false)

            val binder = ChannelCardBinder(idx, view)
            cards.add(binder)
            channelHost.addView(view)
            manager.enableChannel(idx)
            binder.bind()
        }

        btnAddChannel.isEnabled = cards.size < ChannelManager.MAX_CHANNELS
        refreshUrlList()
    }

    private fun refreshChannelList() {
        cards.forEach { it.refreshState() }
    }

    // ---------------- 推流 ----------------

    private fun applyPort() {
        val text = editPort.text.toString().trim()
        val port = text.toIntOrNull()
        if (port == null || port !in 1..65535) {
            txtHttpStatus.text = "端口无效（1–65535）"
            editPort.setText(http.port.toString())
            return
        }
        http.applyPort(port)
        refreshHttpStatus()
        refreshUrlList()
    }

    private fun refreshHttpStatus() {
        if (http.isRunning) {
            txtHttpStatus.text = getString(
                R.string.http_running, UvcNative.nativeGetHttpServerPort(), http.clientCount
            )
            txtHttpStatus.setTextColor(0xFF46C88C.toInt())
        } else {
            txtHttpStatus.text = getString(R.string.http_stopped, http.port)
            txtHttpStatus.setTextColor(0xFFF06464.toInt())
        }
    }

    private fun refreshUrlList() {
        // 地址列表按「已添加的通道」生成，不要求通道已分配摄像头。
        // 否则先插摄像头但还没选设备时，地址列表是空的。
        val channels = manager.enabledChannelIndices().map { it + 1 }
        val endpoints = http.accessEndpoints(channels)

        if (endpoints.isEmpty()) {
            spinnerUrl.adapter = ArrayAdapter(
                this, android.R.layout.simple_spinner_dropdown_item,
                listOf(getString(R.string.http_no_urls))
            )
            updateUrlHint()
            return
        }

        val items = endpoints.map { "${it.url}    —— ${it.label}" }
        val previous = spinnerUrl.selectedItem?.toString()

        val adapter = ArrayAdapter(
            this, android.R.layout.simple_spinner_dropdown_item, items
        )
        spinnerUrl.adapter = adapter

        val keep = items.indexOfFirst { previous != null && it.startsWith(previous.substringBefore("    ——")) }
        if (keep >= 0) spinnerUrl.setSelection(keep)
        updateUrlHint()
    }

    private fun updateUrlHint() {
        val text = spinnerUrl.selectedItem?.toString() ?: run {
            txtUrlHint.text = getString(R.string.http_no_urls)
            return
        }
        txtUrlHint.text = when {
            text.contains("127.0.0.1") -> "只有这台设备自己能打开"
            text.contains("其他内网") -> "可能是 USB / 蜂窝内网，同网设备未必能连"
            else -> "点按复制，在同网电脑的浏览器或 VLC 里打开"
        }
        txtUrlHint.setOnClickListener {
            val url = text.substringBefore("    ——")
            val clipboard = getSystemService(android.content.ClipboardManager::class.java)
            clipboard?.setPrimaryClip(android.content.ClipData.newPlainText("url", url))
            Toast.makeText(this, R.string.http_copied, Toast.LENGTH_SHORT).show()
        }
    }

    private fun refreshDynamicState() {
        cards.forEach { it.refreshDynamic() }
        if (http.isRunning) refreshHttpStatus()
    }

    private fun stopEverything() {
        manager.stopAll()
        refreshChannelList()
    }

    // ---------------- 卡片绑定 ----------------

    private inner class ChannelCardBinder(val channelIndex: Int, val view: View) {

        val slot: ChannelSlot get() = manager.slot(channelIndex)

        private val txtTitle: TextView = view.findViewById(R.id.txtChannelTitle)
        private val btnRemove: Button = view.findViewById(R.id.btnRemoveChannel)
        private val spinnerDevice: Spinner = view.findViewById(R.id.spinnerDevice)
        private val spinnerFormat: Spinner = view.findViewById(R.id.spinnerFormat)
        private val spinnerFps: Spinner = view.findViewById(R.id.spinnerFps)
        private val btnStart: Button = view.findViewById(R.id.btnStart)
        private val chkPreview: CheckBox = view.findViewById(R.id.chkPreview)
        private val imgPreview: ImageView = view.findViewById(R.id.imgPreview)
        private val txtStatus: TextView = view.findViewById(R.id.txtChannelStatus)
        private val txtStats: TextView = view.findViewById(R.id.txtChannelStats)

        private var deviceList: List<UsbDevice> = emptyList()
        private var suppress = false

        fun bind() {
            txtTitle.text = getString(R.string.channel_number, channelIndex + 1)
            btnRemove.isEnabled = channelIndex > 0
            btnRemove.setOnClickListener { removeChannel(channelIndex) }

            spinnerDevice.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onItemSelected(p: AdapterView<*>?, v: View?, position: Int, id: Long) {
                    if (suppress) return
                    onDeviceSelected(position)
                }

                override fun onNothingSelected(p: AdapterView<*>?) {}
            }

            // 先选分辨率，再选帧率（对齐上游 dropdownResolution + dropdownFps 两级联动）
            spinnerFormat.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onItemSelected(p: AdapterView<*>?, v: View?, position: Int, id: Long) {
                    if (suppress) return
                    val mode = slot.modes.getOrNull(position) ?: return
                    manager.selectMode(channelIndex, mode)
                    refreshFpsSpinner()
                }

                override fun onNothingSelected(p: AdapterView<*>?) {}
            }

            spinnerFps.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onItemSelected(p: AdapterView<*>?, v: View?, position: Int, id: Long) {
                    if (suppress) return
                    val mode = slot.selectedMode ?: return
                    val fps = mode.fpsList.getOrNull(position) ?: return
                    manager.selectFps(channelIndex, fps)
                }

                override fun onNothingSelected(p: AdapterView<*>?) {}
            }

            btnStart.setOnClickListener { onStartClicked() }

            chkPreview.setOnCheckedChangeListener { _, checked ->
                if (UvcNative.isLibLoaded) {
                    UvcNative.nativeSetPreviewEnabled(channelIndex, checked)
                }
                if (!checked) imgPreview.setImageDrawable(null)
            }

            refreshDevices(UvcDeviceFinder.findUvcDevices(this@MainActivity))
            refreshFormats()
            refreshState()
        }

        fun refreshDevices(devices: List<UsbDevice>) {
            deviceList = devices
            suppress = true

            val items = mutableListOf("— 未选择（停用）—")
            items.addAll(devices.map { "${UvcDeviceFinder.displayName(it)} [${UvcDeviceFinder.deviceTag(it)}]" })

            spinnerDevice.adapter = ArrayAdapter(
                this@MainActivity, android.R.layout.simple_spinner_dropdown_item, items
            )

            val current = slot.device
            val index = if (current == null) 0 else {
                devices.indexOfFirst { it.deviceName == current.deviceName }.let { if (it < 0) 0 else it + 1 }
            }
            spinnerDevice.setSelection(index)

            suppress = false
        }

        fun refreshFormats() {
            suppress = true
            val items = slot.modes.map { it.sizeLabel }
            spinnerFormat.adapter = ArrayAdapter(
                this@MainActivity, android.R.layout.simple_spinner_dropdown_item,
                if (items.isEmpty()) listOf("—") else items
            )

            val sel = slot.modes.indexOfFirst { m ->
                m.width == slot.selectedMode?.width &&
                    m.height == slot.selectedMode?.height &&
                    m.format == slot.selectedMode?.format
            }
            if (sel >= 0) spinnerFormat.setSelection(sel)
            suppress = false

            refreshFpsSpinner()
        }

        /** 分辨率换了，帧率下拉要跟着换（两级联动）。 */
        fun refreshFpsSpinner() {
            suppress = true
            val mode = slot.selectedMode
            val fpsItems = mode?.fpsLabels() ?: emptyList()

            spinnerFps.adapter = ArrayAdapter(
                this@MainActivity, android.R.layout.simple_spinner_dropdown_item,
                if (fpsItems.isEmpty()) listOf("—") else fpsItems
            )

            if (mode != null) {
                val idx = mode.fpsList.indexOf(slot.selectedFps)
                if (idx >= 0) spinnerFps.setSelection(idx)
            }
            suppress = false
        }

        private fun onDeviceSelected(position: Int) {
            if (position == 0) {
                manager.assignDevice(channelIndex, null)
                refreshFormats()
                refreshState()
                return
            }

            val device = deviceList.getOrNull(position - 1) ?: return

            if (manager.isDeviceInUse(device, channelIndex)) {
                Toast.makeText(this@MainActivity, R.string.status_channel_in_use, Toast.LENGTH_SHORT).show()
                suppress = true
                spinnerDevice.setSelection(0)
                suppress = false
                return
            }

            if (!usbManager.hasPermission(device)) {
                txtStatus.text = getString(R.string.status_waiting_permission)
                requestPermission(device)
                return
            }

            val err = manager.assignDevice(channelIndex, device)
            if (err != null) {
                txtStatus.text = err
                txtStatus.setTextColor(0xFFF06464.toInt())
            } else {
                txtStatus.setTextColor(0xFF9696A2.toInt())
            }
            refreshFormats()
            refreshState()
        }

        private fun onStartClicked() {
            if (slot.running) {
                manager.stopChannel(channelIndex)
                btnStart.setText(R.string.switch_stream)
                // 全部停了就释放保活锁
                if (!anyChannelRunning()) keeps.release()
            } else {
                val err = manager.startChannel(channelIndex)
                if (err != null) {
                    txtStatus.text = err
                    txtStatus.setTextColor(0xFFF06464.toInt())
                    return
                }
                txtStatus.setTextColor(0xFF9696A2.toInt())
                btnStart.setText(R.string.switch_stream_stop)

                // 前台服务 + 保活锁：切到别的应用后仍然在传
                CaptureKeepAlive.setWantStreaming(this@MainActivity, true)
                keeps.acquire()
                CaptureService.start(this@MainActivity)
                manager.applyRouteTable()
            }
            refreshState()
        }

        fun refreshState() {
            val running = slot.running
            btnStart.setText(if (running) R.string.switch_stream_stop else R.string.switch_stream)
            spinnerDevice.isEnabled = !running
            spinnerFormat.isEnabled = !running
            spinnerFps.isEnabled = !running

            if (slot.status.isNotBlank()) {
                txtStatus.text = slot.status
            }
            refreshDynamic()
        }

        fun refreshDynamic() {
            if (!UvcNative.isLibLoaded) return

            val subs = UvcNative.nativeSubscriberCount(channelIndex)
            val frames = UvcNative.nativeFrameCount(channelIndex)
            txtStats.text = getString(R.string.status_fps, subs, frames)

            if (!chkPreview.isChecked) return

            val jpeg = UvcNative.nativeTakePreviewJpeg(channelIndex) ?: return
            if (jpeg.isEmpty()) return

            try {
                val bmp: Bitmap = BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size) ?: return
                imgPreview.setImageBitmap(bmp)
            } catch (_: Throwable) {
            }
        }
    }
}
