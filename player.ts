let baRunning = false

// Each LZ4 block starts with a reset frame; remaining frames are XOR deltas.
function baDecode(pos: number, end: number, dest: Buffer) {
    let write = 0
    while (pos < end) {
        const token = baVideo[pos++]
        let literals = token >> 4
        if (literals == 15) {
            let more = 255
            while (more == 255) {
                more = baVideo[pos++]
                literals += more
            }
        }
        for (let i = 0; i < literals; ++i) {
            dest[write++] = baVideo[pos++]
        }
        if (pos >= end) break
        const distance = baVideo[pos] | (baVideo[pos + 1] << 8)
        pos += 2
        let count = token & 15
        if (count == 15) {
            let more = 255
            while (more == 255) {
                more = baVideo[pos++]
                count += more
            }
        }
        let read = write - distance
        for (let i = 0; i < count + 4; ++i) {
            dest[write++] = dest[read++]
        }
    }
}

function baWait(until: number) {
    const delay = until - input.runningTime()
    if (delay > 0) basic.pause(delay)
}

function baPlayMusic(start: number) {
    let ticks = 0
    for (let pos = 0; pos < baAudio.length; pos += 3) {
        const hz = baAudio[pos] | (baAudio[pos + 1] << 8)
        ticks += baAudio[pos + 2]
        const remaining = start + Math.idiv(ticks * 15000, 138) - input.runningTime()
        if (remaining > 0) music.playTone(hz, remaining)
    }
}

function baDraw(target: Bitmap, frame: Buffer) {
    const scale = Math.idiv(160, baWidth)
    const rowBytes = Math.idiv(baWidth, 8)
    target.fill(15)
    for (let y = 0; y < baHeight; ++y) {
        let whiteStart = -1
        for (let x = 0; x <= baWidth; ++x) {
            const white = x < baWidth && (frame[y * rowBytes + (x >> 3)] & (0x80 >> (x & 7))) != 0
            if (white) {
                if (whiteStart < 0) whiteStart = x
            } else if (whiteStart >= 0) {
                target.fillRect(whiteStart * scale, y * scale, (x - whiteStart) * scale, scale, 1)
                whiteStart = -1
            }
        }
    }
}

function play_bad_apple() {
    if (baRunning) return
    baRunning = true
    const target = screen()
    const frameBytes = Math.idiv(baWidth * baHeight, 8)
    const frame = pins.createBuffer(frameBytes)
    const block = pins.createBuffer(frameBytes * baBlockFrames)
    let pos = 0
    let nextByte = 0
    music.setVolume(255)
    const start = input.runningTime()
    control.inBackground(function () { baPlayMusic(start) })
    for (let i = 0; i < baFrames; ++i) {
        if (i % baBlockFrames == 0) {
            const count = baVideo[pos] | (baVideo[pos + 1] << 8)
            pos += 2
            baDecode(pos, pos + count, block)
            pos += count
            nextByte = 0
            frame.fill(0)
        }
        for (let j = 0; j < frameBytes; ++j) {
            frame[j] ^= block[nextByte++]
        }
        baWait(start + Math.idiv(i * 1000, baFps))
        baDraw(target, frame)
    }
    baWait(start + Math.idiv(baFrames * 1000, baFps))
    baRunning = false
}
