# ESP32-P4 LVGL 게임 컬렉션

이 프로젝트는 ESP32-P4 Function Evaluation Board에서 LVGL v8을 사용한 두 가지 게임을 제공합니다.

## 🎮 게임 목록

### 1. TETRIS (테트리스)
- 클래식 테트리스 게임
- 7가지 테트로미노 조각 (I, O, T, S, Z, J, L)
- 4방향 회전 및 wall kick 지원
- 라인 클리어 및 레벨 시스템
- Next piece 미리보기

### 2. FRUIT MATCH (과일 매치)
- Tetris 스타일 떨어지기 퍼즐 게임
- 6가지 과일 타입 (다양한 색상)
- 3개 이상 같은 과일 매칭 시 제거
- 연쇄 매칭 시스템
- 색상별 과일 심볼 디자인

## 🔧 하드웨어 사양

- **MCU**: ESP32-P4 (360MHz dual-core)
- **Display**: 7-inch 1024x600 LCD (MIPI-DSI)
- **Touch**: GT911 capacitive touch controller
- **Memory**: 16MB Flash, 32MB PSRAM (200MHz)
- **Board**: ESP32-P4 Function Evaluation Board (JC1060P470)

## 📦 소프트웨어 요구사항

- ESP-IDF v5.3 이상 (v5.4 권장)
- LVGL v8.4
- Python 3.8+

## 🚀 빌드 및 플래시

### ESP-IDF 명령 프롬프트에서:

```bash
# 프로젝트 디렉토리로 이동
cd d:\ESP32\ESP32-P4\Project\lvgl_test1\lvgl_demo_v8

# 빌드
idf.py build

# 플래시 및 모니터 (COM 포트 확인 필요)
idf.py -p COM3 flash monitor
```

### VSCode에서:

- `Ctrl+E, B`: 빌드
- `Ctrl+E, F`: 플래시
- `Ctrl+E, M`: 모니터

## 🎯 게임 조작법

### Tetris
- ⬅️ **왼쪽**: 조각 왼쪽 이동
- ⬇️ **아래**: 한 칸 내리기
- 🔄 **회전**: 조각 회전
- ➡️ **오른쪽**: 조각 오른쪽 이동
- ⬇️ **드롭**: 즉시 낙하
- **MENU**: 메인 메뉴로 복귀

### Fruit Match
- ⬅️ **왼쪽**: 조각 왼쪽 이동
- ⬇️ **아래**: 한 칸 빠르게 내리기 (+1점)
- 🔄 **회전**: 조각 모양 변경
- ➡️ **오른쪽**: 조각 오른쪽 이동
- ⬇️ **드롭**: 즉시 바닥까지 (+2점/칸)
- **MENU**: 메인 메뉴로 복귀

## 📁 프로젝트 구조

```
lvgl_demo_v8/
├── main/
│   ├── main.c           # 메인 진입점 및 하드웨어 초기화
│   ├── menu.c/h         # 게임 선택 메뉴
│   ├── game.c/h         # Tetris 게임
│   └── hexa_game.c/h    # Fruit Match 게임
├── partitions.csv       # Flash 파티션 설정
├── sdkconfig.defaults   # 기본 설정
└── CMakeLists.txt       # CMake 빌드 설정
```

## ⚙️ 주요 설정

### 성능 최적화
- `CONFIG_COMPILER_OPTIMIZATION_PERF`: 성능 최적화 컴파일
- `CONFIG_SPIRAM_XIP_FROM_PSRAM`: PSRAM에서 코드 실행
- `CONFIG_FREERTOS_HZ=1000`: 1ms 틱 레이트

### LVGL 설정
- 15ms 디스플레이 리프레시 주기
- PSRAM 사용 커스텀 메모리 관리
- 성능 모니터 활성화
- Montserrat 폰트 다양한 크기 지원 (8px-44px)

### 메모리 최적화
- 대형 배열을 PSRAM에 배치 (`EXT_RAM_NOINIT_ATTR`)
- Canvas 버퍼 PSRAM 사용
- L2 캐시 256KB 설정

## 🎨 디자인 특징

### Tetris
- 다크 블루 배경 (#0F3460)
- 밝은 네온 컬러 블록
- 모던 UI 디자인

### Fruit Match
- 다크 퍼플 배경 (#1A1A40)
- 핑크/퍼플 그라디언트 테마
- 과일별 고유 색상 및 심볼

## 🐛 문제 해결

### 터치가 작동하지 않을 때
- GT911 I2C 주소: 0x14 (INT pin HIGH during reset)
- I2C 포트: I2C_NUM_0
- SDA: GPIO 7, SCL: GPIO 8

### 디스플레이 화면에 흰 줄이 보일 때
- DPI Clock을 58MHz로 감소 (설정됨)
- Lane Bit Rate: 550 Mbps

### 빌드 에러 발생 시
```bash
# 전체 클린 빌드
idf.py fullclean
idf.py build
```

## 📝 개발 노트

- **터치 스케일링**: 800x480 → 1024x600 자동 변환
- **메모리 관리**: PSRAM 활용으로 DIRAM 오버플로우 방지
- **게임 로직**: 타이머 기반 자동 진행
- **Canvas 렌더링**: 효율적인 그래픽 업데이트

## 📄 라이선스

이 프로젝트는 MIT 라이선스를 따릅니다.
