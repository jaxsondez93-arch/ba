.section .audio,"a",%progbits
.global audio_data
audio_data:
.incbin "build/audio.bin"

.section .video,"a",%progbits
.global video_data
video_data:
.incbin "build/video.bin"
