"""
마을방송 ADPCM 8kHz 샘플 생성 스크립트
Edge TTS로 한국어 음성 생성 후 ADPCM 8kHz WAV로 변환
"""
import asyncio
import os
import sys
import subprocess
import edge_tts

# Windows 콘솔 인코딩 설정
if sys.platform == 'win32':
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sys.stderr.reconfigure(encoding='utf-8', errors='replace')

FFMPEG = r"C:\Users\siriu\AppData\Local\Microsoft\WinGet\Packages\Gyan.FFmpeg_Microsoft.Winget.Source_8wekyb3d8bbwe\ffmpeg-8.1-full_build\bin\ffmpeg.exe"
OUTPUT_DIR = os.path.join(os.path.dirname(__file__), "assets")
VOICE = "ko-KR-InJoonNeural"  # 한국어 남성 (안내방송 느낌)

# 마을방송 안내 멘트 10개
MESSAGES = [
    {
        "filename": "01_morning_greeting",
        "text": "주민 여러분 안녕하십니까. 좋은 아침입니다. 오늘의 마을 소식을 알려드리겠습니다. 오늘 날씨는 맑고 기온은 영상 십오도에서 이십오도 사이가 되겠습니다. 외출 시 가벼운 겉옷을 준비해 주시기 바랍니다. 좋은 하루 되십시오."
    },
    {
        "filename": "02_water_maintenance",
        "text": "주민 여러분께 안내 말씀 드립니다. 내일 오전 아홉시부터 오후 두시까지 마을 상수도 정기 점검이 실시됩니다. 점검 시간 동안 단수가 예상되오니, 미리 생활용수를 준비해 주시기 바랍니다. 불편을 드려 죄송합니다."
    },
    {
        "filename": "03_village_event",
        "text": "주민 여러분 반가운 소식입니다. 이번 주 토요일 오전 열시에 마을회관에서 주민 화합 행사가 열립니다. 다양한 먹거리와 문화 공연이 준비되어 있으니, 가족과 함께 많은 참여 부탁드립니다. 감사합니다."
    },
    {
        "filename": "04_emergency_weather",
        "text": "긴급 안내 말씀 드립니다. 기상청에서 오늘 오후부터 내일 새벽까지 강한 비바람이 예상된다고 발표하였습니다. 주민 여러분께서는 외출을 자제하시고, 창문과 대문을 잘 닫아 주시기 바랍니다. 하천 근처에는 가까이 가지 마십시오."
    },
    {
        "filename": "05_garbage_collection",
        "text": "환경 안내 말씀 드립니다. 이번 주 수요일은 재활용 쓰레기 수거일입니다. 재활용품은 종류별로 분리하여 오전 여덟시까지 지정된 장소에 배출해 주시기 바랍니다. 깨끗한 마을 만들기에 협조해 주셔서 감사합니다."
    },
    {
        "filename": "06_health_checkup",
        "text": "보건 안내 말씀 드립니다. 다음 주 월요일부터 금요일까지 마을회관에서 무료 건강검진이 실시됩니다. 대상은 육십오세 이상 어르신이며, 신분증을 지참하시고 방문해 주시기 바랍니다. 많은 이용 바랍니다."
    },
    {
        "filename": "07_road_construction",
        "text": "교통 안내 말씀 드립니다. 마을 입구 도로 보수 공사가 오늘부터 일주일간 진행됩니다. 공사 구간은 차량 통행이 제한되오니 우회 도로를 이용해 주시기 바랍니다. 안전 운전에 유의해 주십시오."
    },
    {
        "filename": "08_farming_notice",
        "text": "농업 안내 말씀 드립니다. 이번 주부터 벼 방제 작업이 시작됩니다. 방제 기간 중에는 논 주변 출입을 삼가해 주시고, 애완동물이 농경지에 들어가지 않도록 주의해 주시기 바랍니다. 풍년 농사를 기원합니다."
    },
    {
        "filename": "09_lost_found",
        "text": "주민 여러분께 알림 말씀 드립니다. 오늘 오전 마을회관 앞에서 검정색 지갑이 발견되었습니다. 분실하신 분께서는 이장님 댁 또는 마을회관으로 연락 주시기 바랍니다. 연락처는 공이, 일이삼, 사오육칠 입니다."
    },
    {
        "filename": "10_evening_closing",
        "text": "주민 여러분, 오늘 하루도 수고 많으셨습니다. 저녁 시간 화재 예방을 위해 가스 밸브와 전기 콘센트를 확인해 주시기 바랍니다. 문단속도 잊지 마시고, 편안한 밤 되십시오. 이상 마을 방송을 마치겠습니다."
    },
]


async def generate_tts(text, output_mp3):
    """Edge TTS로 음성 생성"""
    communicate = edge_tts.Communicate(text, VOICE, rate="-10%")
    await communicate.save(output_mp3)


def convert_to_adpcm(input_mp3, output_wav):
    """ffmpeg으로 ADPCM 8kHz mono WAV 변환"""
    cmd = [
        FFMPEG, "-y", "-i", input_mp3,
        "-ar", "8000",          # 8kHz 샘플레이트
        "-ac", "1",             # 모노
        "-acodec", "adpcm_ima_wav",  # IMA-ADPCM
        "-block_size", "256",   # 블록 크기
        output_wav
    ]
    subprocess.run(cmd, capture_output=True, check=True)


async def main():
    os.makedirs(OUTPUT_DIR, exist_ok=True)
    temp_dir = os.path.join(OUTPUT_DIR, "temp")
    os.makedirs(temp_dir, exist_ok=True)

    for i, msg in enumerate(MESSAGES):
        print(f"[{i+1}/10] 생성 중: {msg['filename']}")

        mp3_path = os.path.join(temp_dir, f"{msg['filename']}.mp3")
        wav_path = os.path.join(OUTPUT_DIR, f"{msg['filename']}.wav")

        # TTS 생성
        await generate_tts(msg["text"], mp3_path)
        print(f"  TTS 완료: {mp3_path}")

        # ADPCM 변환
        convert_to_adpcm(mp3_path, wav_path)
        file_size = os.path.getsize(wav_path)
        print(f"  ADPCM 변환 완료: {wav_path} ({file_size // 1024} KB)")

    # temp 폴더 정리
    import shutil
    shutil.rmtree(temp_dir)

    print("\n=== 완료 ===")
    print(f"출력 폴더: {OUTPUT_DIR}")
    total = sum(os.path.getsize(os.path.join(OUTPUT_DIR, f)) for f in os.listdir(OUTPUT_DIR) if f.endswith('.wav'))
    print(f"총 파일 크기: {total // 1024} KB")


if __name__ == "__main__":
    asyncio.run(main())
