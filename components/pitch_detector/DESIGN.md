# pitch_detector 설계 문서

> 상태: **P1 (DSP 코어), P2 (ESPHome 연동), P3 (NoteTracker·MelodyMatcher) 완료, 다음은 P4 (하드웨어 검증과 문서).** 마이크 → 분석 태스크 → NoteTracker → `note`/`voiced` 센서, `on_note`/`on_note_end`/`on_melody` 트리거, `history`가 동작한다.
> 사용자용 설명은 구현 후 같은 폴더의 README.md에 쓰고, 이 문서는 설계 기록과 인계 문서다. 정식 전환 때 삭제한다.
> 결정 사항은 [11. 결정 사항](#11-결정-사항)에 모두 확정되어 있다.

## 1. 목표

마이크로 들어오는 소리에서 **단음의 음 높이**를 실시간으로 추출해 Home Assistant 센서로 노출한다.
그리고 **미리 등록한 멜로디를 연주하면 자동화를 실행**한다 (예: 휘파람으로 "미레도레미미미"를 불면 문 열기).

### 범위 (1차)

- 포함
  - 단음 음 높이 검출: 주파수(Hz), 음 이름(`A4`), cent 편차, 신뢰도
  - 음 확정(안정화): 흔들림과 비브라토를 하나의 음으로 묶고 음의 시작과 끝 이벤트를 만든다
  - 멜로디 매칭: 확정된 음 순서를 등록 패턴과 비교해서 `on_melody` 트리거를 실행한다
  - 입력 음원: 휘파람, 노래/허밍, 악기 (세 가지 모두)
- 제외 (후속 과제로만 기록)
  - LVGL 튜너 화면 패키지
  - 코드(화음) 인식 (크로마그램)
  - 리듬(음 길이) 매칭, 악보/MIDI 채보 출력
  - 화자 인식이나 보안 인증 수준의 잠금 (13장 참고)

### 핵심 결정

- **ESPHome 공식 `microphone`을 `microphone_source`로 받는다.** 마이크 드라이버(I2S, PDM)는 공식 컴포넌트가 처리하고, 이 컴포넌트는 분석만 한다. 레포의 `sip_client`와 같은 방식이다.
- **음 높이 검출은 YIN 알고리즘(시간 영역)으로 한다.** FFT 피크 방식은 저음 해상도가 부족하고 배음을 기본음으로 잘못 잡는다 (4장).
- **DSP 코어는 ESPHome에 의존하지 않는 순수 C++로 분리한다.** 호스트에서 합성 신호로 단위 테스트한다 (`tests/native/`, uartex_parser와 같은 방식).
- **분석은 전용 FreeRTOS 태스크에서 하고, `loop()`에서는 결과 퍼블리시와 트리거 실행만 한다.**

## 2. 하드웨어 및 플랫폼 제약

첫 검증 보드는 **M5Stack Atom Echo**와 **Home Assistant Voice PE**다. 레포에 두 보드의 SIP 패키지가 이미 있다.

| 항목 | Atom Echo | Voice PE |
|---|---|---|
| 칩 | ESP32 (PICO-D4), 듀얼코어 240 MHz, FPU 있음 | ESP32-S3, 듀얼코어 240 MHz, SIMD |
| PSRAM | **없음.** 내부 SRAM만 쓴다 | 있음 |
| 마이크 | SPM1423 PDM MEMS (I2S PDM 모드) | XMOS XU316 오디오 프런트엔드 경유 I2S, 32bit stereo |
| 레포 패키지 설정 | `packages/sip/atom_echo/atom_echo.yaml`: **`sample_rate: 8000`** (SIP G.711용) | `packages/sip/voice_pe/voice_pe.yaml`: `sample_rate: 16000`, `bits_per_sample: 32bit`, `channel: stereo` |
| 마이크 공유 | sip_client | voice_assistant, micro_wake_word, sip_client |
| 주의 | 8 kHz면 휘파람 고음(2–3 kHz) 정확도가 떨어진다 (4.4). 단독 기기는 16 kHz 권장 | XMOS의 잡음 억제나 AGC가 파형을 바꿀 수 있다. 두 채널 중 어느 쪽이 덜 가공된 신호인지 실측 필요 (12장) |

- 프레임워크: **ESP-IDF 전용**으로 시작한다 (분석 태스크, 링버퍼). Arduino는 요청이 있을 때 검토한다.
- 샘플레이트는 **8 kHz와 16 kHz를 지원**한다. 마이크의 `get_audio_stream_info()`에서 읽어 프레임 길이를 자동으로 맞춘다. 그 밖의 값(22.05/44.1/48 kHz)은 설정 검증에서 경고한다 (연산량 증가).
- 입력 포맷은 `microphone_source_schema(16, 16, 1, 1)`, 즉 16bit mono다. 32bit stereo(Voice PE)는 `MicrophoneSource`가 비트 변환을 하고 `channels: [0]` 또는 `[1]`로 채널을 고른다.

## 3. 구조

```
microphone (i2s_audio, 공식)
   │  data callback (마이크 태스크 문맥, 블록 금지)
   ▼
MicrophoneSource (16bit mono 변환, gain_factor)
   │  int16 PCM
   ▼
RingBuffer (esphome::RingBuffer, 약 2프레임 분량)
   │
   ▼
분석 태스크 (FreeRTOS, 낮은 우선순위)
   ├─ DC 제거 + 레벨 게이트 (RMS dBFS)
   └─ YIN 음 높이 검출 → (f0, confidence)
   │  결과 큐 (FreeRTOS queue, 고정 크기 구조체: 유성 여부, f0, 신뢰도, 레벨, 시각, epoch)
   ▼
loop() (메인 태스크)
   ├─ NoteTracker: 중앙값 필터, 히스테리시스, 최소 지속시간 → 음 시작/끝 이벤트
   ├─ MelodyMatcher: 최근 음 목록 vs 등록 패턴
   ├─ sensor / text_sensor 퍼블리시 (스로틀)
   └─ on_note / on_note_end / on_melody 트리거 실행
```

파일 구성 (ESPHome 빌드에서 하위 폴더 없이 확실히 컴파일되도록 `dsp_` 접두어의 평면 구조로 둔다):

| 파일 | 내용 | ESPHome 의존 |
|---|---|---|
| `dsp_yin.h/.cpp` | YIN 음 높이 검출 (P1 완료) | 없음 |
| `dsp_preprocess.h/.cpp` | int16→float, DC 제거, 프레임 레벨 (P1 완료) | 없음 |
| `dsp_note.h/.cpp` | 주파수 ↔ MIDI 번호, 음 이름 변환 (P1 완료) | 없음 |
| `dsp_note_tracker.h/.cpp` | 음 안정화, 시작/끝 이벤트 (P3 완료) | 없음 |
| `dsp_melody_matcher.h/.cpp` | 패턴 매칭 (P3 완료) | 없음 |
| `melody.py` | 패턴 파싱(영문·한글 계이름 → MIDI 번호)과 검증 (P3 완료). 이름 파싱은 C++가 아니라 설정 단계의 Python이 한다 | Python |
| `pitch_detector.h/.cpp` | 컴포넌트, 마이크 연결, 링버퍼, 분석 태스크, 결과 큐, 퍼블리시 (P2 완료) | 있음 |
| `automation.h` | 액션 `start`/`stop`/`reset_melody`, 컨디션 `is_running`, 트리거 `on_note`/`on_note_end` (P3 완료) | 있음 |
| `__init__.py`, `const.py`, `sensor.py`, `text_sensor.py`, `binary_sensor.py` | 설정 스키마, 프리셋, 최종 검증, 코드 생성 (P2 완료) | 있음 |

## 4. 신호 처리

### 4.1 프레임

| 샘플레이트 | 프레임 길이 N | 홉 | 프레임 시간 | 갱신 주기 |
|---|---|---|---|---|
| 16 kHz | 1024 | 512 | 64 ms | 32 ms (약 31회/초) |
| 8 kHz | 512 | 256 | 64 ms | 32 ms |

프레임 시간 64 ms 안에 최저 주파수(기본 70 Hz, 주기 14 ms)가 2주기 이상 들어가야 한다. YIN 적분 창 W = N/2, 지연 범위는 τmax = fs/f_min까지다.

### 4.2 전처리

1. int16 → float 변환 (정규화 ±1.0)
2. DC 제거: 1차 고역통과 필터 (차단 약 40 Hz). PDM 마이크의 DC 오프셋과 저주파 진동을 없앤다.
3. 레벨 게이트: 프레임 RMS를 dBFS로 계산해서 `min_level`(기본 -50 dBFS, 실측으로 조정) 미만이면 무음으로 처리하고 YIN을 건너뛴다. 레벨 값은 디버그 센서로도 노출한다.

### 4.3 YIN

1. 차분 함수 d(τ) = Σ (x[j] − x[j+τ])², τ = τmin…τmax
2. 누적 평균 정규화 d'(τ)
3. 절대 임계값(기본 0.15) 아래로 처음 내려가는 지점의 국소 최솟값 τ*를 찾는다. 없으면 무성음으로 처리한다.
4. τ* 주변 3점 포물선 보간으로 소수점 τ를 구하고 f0 = fs / τ로 계산한다.
5. 신뢰도 = 1 − d'(τ*)

P1 구현에서 합성 신호 테스트(9.1)를 만족시키려고 아래 두 가지를 추가했다 (임계값 기본 0.15는 그대로다).

- **보간**: 정규화된 d'가 아니라 **원본 차분 d(τ)** 에 보간한다. d'는 τ에 비례하는 정규화 계수 때문에 고음에서 최대 약 25 cent 치우쳤다. 또 τ가 큰 저음은 3점이 아니라 τ* ± max(1, τ*/12) 범위의 최소제곱 포물선을 써서 잡음에 강하게 했다 (τ < 24면 3점과 같다).
- **옥타브 보호**: 잡음이 있으면 진짜 주기의 d'가 임계값을 살짝 넘고 2배 지연이 먼저 임계값을 통과할 수 있다. τ*/2 또는 τ*/3 근처에 임계값 + 0.1 이하이고 d'(τ*) + 0.1 이하인 극소점이 있으면 그 짧은 지연을 택한다.

연산량 (16 kHz, f_min 70 Hz → τmax ≈ 229, W = 512): 프레임당 약 12만 회 곱셈·덧셈, 초당 약 370만 회다. ESP32 FPU로 수 ms면 끝난다고 추정한다 (P2에서 측정). 부족하면 차분 함수를 FFT 자기상관(esp-dsp)으로 바꾼다. 이것은 최적화 선택지로만 둔다.

### 4.4 고음 정확도 한계

지연 τ가 작을수록 보간 오차의 영향이 커진다.

| 주파수 | 16 kHz에서 τ | 8 kHz에서 τ | 비고 |
|---|---|---|---|
| 500 Hz | 32 | 16 | 문제없음 |
| 1500 Hz | 10.7 | 5.3 | 8 kHz는 cent 오차가 커짐 |
| 3000 Hz | 5.3 | 2.7 | 8 kHz에서는 음 구분이 불안정. Nyquist(4 kHz)에도 근접 |

→ **휘파람은 16 kHz를 권장하고**, 8 kHz에서는 `max_frequency` 기본값을 1500 Hz로 낮춘다. 음 이름 판정은 ±50 cent 안에만 들면 되므로 16 kHz면 3 kHz까지 충분하다고 추정한다 (P1 합성 신호 테스트로 확인).

### 4.5 음원별 기본값

`source` 옵션은 프리셋이고, 개별 값으로 덮어쓸 수 있다.

| source | 주파수 범위 | 최소 지속 | 히스테리시스 | 비고 |
|---|---|---|---|---|
| `whistle` | 400–3500 Hz | 80 ms | 40 cent | 깨끗한 단음 |
| `voice` | 70–1000 Hz | 120 ms | 60 cent | 비브라토와 음 사이 미끄러짐이 많음 |
| `instrument` | 60–2500 Hz | 60 ms | 40 cent | 배음이 많아 옥타브 오류 주의 |
| `any` (기본) | 70–3000 Hz | 100 ms | 50 cent | 세 음원 겸용 |

## 5. 음 확정 (NoteTracker)

1. 유성 프레임의 f0를 MIDI 실수값 m = 69 + 12·log2(f0 / a4)로 바꾼다.
2. 최근 5프레임 중앙값 필터를 적용한다 (튀는 값과 옥타브 오류 1–2프레임 제거).
3. **음 시작**: 반올림한 음이 `min_note_duration` 동안 유지되면 확정하고 `on_note`를 발생시킨다.
4. **음 유지**: 현재 음 중심에서 `hysteresis`(cent)보다 많이 벗어나지 않으면 같은 음으로 본다. 비브라토로 음이 바뀌는 것을 막는다.
5. **음 끝**: 무성음이나 무음이 `release`(기본 80 ms) 이상 이어지거나 다른 음이 확정되면 `on_note_end`(길이 포함)를 발생시킨다.
6. **같은 음 반복**("솔 솔"): 레벨이 `retrigger_db`(기본 6 dB) 이상 떨어졌다가 다시 오르면 새 음으로 본다. 멜로디 매칭은 기본적으로 연속된 같은 음을 하나로 합치므로(6.2) 이 판정이 틀려도 매칭에는 영향이 없다.

## 6. 멜로디 매칭 (MelodyMatcher)

### 6.1 동작

- 확정된 음을 최근 32개 순환 버퍼에 쌓는다 (음 번호, 시작 시각).
- 새 음이 확정될 때마다 각 패턴의 끝부분이 일치하는지 검사한다 (suffix 매칭). 앞에 다른 음을 연주했어도 마지막 N음이 맞으면 인정한다.
- 음 사이 간격이 `max_gap`(기본 2 s)을 넘으면 버퍼를 비운다. 간격은 **앞 음이 끝난 시각부터 다음 음이 시작한 시각까지의 무음**으로 잰다. 앞 음이 무음을 거쳐 끝났으면 note-off 시각(마지막 프레임)을, 다음 음이 바로 이어서 확정돼 앞 음을 대체했으면 간격 0으로 본다. 그래서 `max_gap`보다 길게 끄는 음이 있어도 매칭이 끊기지 않는다 (매처는 `on_note_end(end_ms)`를 받는다). `max_gap`은 패턴마다 달라서, 공유 버퍼를 비우는 대신 패턴별로 최근 음을 거슬러 가며 간격을 검사한다 (모든 패턴이 허용하지 않는 간격이면 실제로 비운다).
- 매칭 후 `cooldown`(기본 3 s) 동안은 같은 패턴을 다시 발생시키지 않는다. `reset_melody`는 버퍼와 `cooldown`을 모두 초기화한다.
- `merge_repeats`의 "같은 음"은 비교 기준으로 판단한다: `relative`와 `absolute`는 같은 MIDI 번호, `pitch_class`는 같은 음 이름. 직전 음과 같은 음이 또 들어오면 합친 입력은 달라지지 않으므로 그 패턴은 다시 검사하지 않는다 (cooldown 뒤 반복음으로 재발동하지 않게).

### 6.2 매칭 모드 (`match`)

| 모드 | 의미 | 적합한 경우 |
|---|---|---|
| `relative` (**기본값**) | 음 사이 **간격(반음 수)**만 비교. 조성과 옥타브 무관 | 노래와 허밍. 사람은 같은 키로 부르기 어렵다 |
| `pitch_class` | 음 이름만 비교, 옥타브 무시 | 휘파람과 악기. 정확한 음이어야 할 때 |
| `absolute` | 옥타브까지 비교 | 악기 퍼즐 (특정 건반) |

- `merge_repeats: true`(기본): 패턴과 입력 모두 연속된 같은 음을 하나로 합쳐서 비교한다.
- `tolerance`: 간격 허용 오차. 기본 0 (정확히 일치), `relative`에서 1이면 ±1 반음까지 허용한다.
- 리듬은 1차에서 비교하지 않는다.

### 6.3 패턴 표기

```yaml
notes: "E D C D E E E"        # 문자열 (공백 구분)
notes: [E4, D4, C4, D4, E4]   # 리스트
notes: "미 레 도 레 미 미 미"   # 한글 계이름
notes: [E4, 레4, C4]          # 섞어 써도 됨
```

- 영문: `C`, `C#`, `Db`, `C4`, `Bb3` (대문자 A–G만. 소문자 `b`는 내림표). `pitch_class`와 `relative` 모드에서는 옥타브를 생략할 수 있다. `absolute`에서 옥타브가 없으면 설정 오류다.
- 옥타브를 생략한 음은 **4옥타브**로 본다. `pitch_class`는 음 이름만 보므로 상관없고, `relative`는 "한 옥타브 안에서 적은 그대로" 읽힌다 (`C D E`는 오름, `B C`는 11반음 내림). 옥타브를 넘나드는 멜로디는 옥타브를 적는다 (`A4 B4 C5`).
- 한글: `도 레 미 파 솔 라 시`, 올림/내림은 `도#`, `레b`
- 파싱과 검증은 Python 설정 단계에서 하고, C++에는 MIDI 번호 배열만 넘긴다.
- 패턴 길이는 최소 3음으로 한다 (오류). 너무 짧으면 오작동이 잦으므로 5음 미만이면 경고한다. `merge_repeats: true`일 때는 연속된 같은 음을 합친 뒤에도 3음 이상이어야 한다 (`C C C C C`는 오류).

## 7. YAML API (안)

```yaml
microphone:
  - platform: i2s_audio
    id: mic
    # ...

pitch_detector:
  id: pitch
  microphone:
    microphone: mic
    channels: [0]
  source: any                 # whistle | voice | instrument | any
  # 개별 덮어쓰기 (모두 선택)
  min_frequency: 70Hz
  max_frequency: 3000Hz
  min_level: -50dB
  confidence_threshold: 0.85
  min_note_duration: 100ms    # NoteTracker. 기본값은 source 프리셋 (4.5)
  hysteresis: 50              # cent. 기본값은 source 프리셋
  release: 80ms               # 이 시간 동안 무성음이면 음이 끝남
  a4_reference: 440Hz
  note_names: english         # english (C4) | solfege (도4)
  auto_start: true            # 부팅 시 분석 시작

  on_note:                    # 변수 x: NoteEvent (midi, name, frequency, cents)
    - logger.log:
        format: "note %s"
        args: [x.name.c_str()]
  on_note_end: []             # 변수 x: NoteEvent + duration_ms
  on_melody:
    - notes: "E D C D E E E"
      match: relative
      max_gap: 2s
      cooldown: 3s
      then:
        - switch.turn_on: door_relay

sensor:
  - platform: pitch_detector
    pitch_detector_id: pitch
    frequency:  { name: "Pitch" }         # Hz
    cents:      { name: "Pitch cents" }
    confidence: { name: "Pitch confidence" }
    level:      { name: "Mic level" }     # dBFS (디버그용)

text_sensor:
  - platform: pitch_detector
    note:    { name: "Note" }             # "A4", 무음이면 ""
    history: { name: "Recent notes" }     # "E D C D E" (패턴 등록 보조)

binary_sensor:
  - platform: pitch_detector
    voiced: { name: "Note playing" }
```

액션과 컨디션: `pitch_detector.start`, `pitch_detector.stop`, `pitch_detector.reset_melody`, `pitch_detector.is_running`

### 7.1 퍼블리시 정책

- `note`, `history`, `voiced`: 값이 바뀔 때만 퍼블리시한다.
- `frequency`, `cents`, `confidence`, `level`: 분석은 초당 약 31회지만 **기본 500 ms 간격으로 스로틀**한다. HA DB와 API 부하를 줄이기 위해서다. `publish_interval`로 조정할 수 있다.
- 트리거(`on_note`, `on_melody`)는 스로틀 없이 즉시 실행한다.

P2 구현 결정:

- 무성음 프레임의 `frequency`와 `cents`는 **NaN(HA에서 unknown)을 한 번 퍼블리시**하고, 다시 유성음이 될 때까지 반복하지 않는다. `confidence`는 무성음이면 0, `level`은 항상 퍼블리시한다 (둘 다 `publish_interval`마다, 마지막 프레임 값).
- 레벨 게이트(`min_level`) 미달 프레임은 YIN을 건너뛰고 `confidence` 0, 무성음으로 처리한다. YIN이 유성음으로 판정해도 `confidence`가 `confidence_threshold` 미만이면 무성음으로 본다 (이때 `confidence`는 실제 값을 보여 준다).
- P2의 `note`와 `voiced`는 2프레임 디바운스 임시 구현이었고, **P3에서 NoteTracker 출력으로 교체했다** (7.2). 퍼블리시 규칙 "바뀔 때만"은 그대로다.
- `stop()`하면 `note`는 `""`, `voiced`는 off, `frequency`/`cents`는 NaN으로 한 번 정리해서 마지막 값이 남지 않게 한다. 부팅 직후에도 `note`와 `voiced`는 `""`/off로 시작한다.
- 로그: 음이 바뀔 때만 DEBUG 한 줄. 10초마다 VERBOSE로 프레임 수, 드롭 수, 최대 처리 시간(µs), 태스크 스택 여유(B)를 남긴다. 드롭이 있으면 WARN.

### 7.2 P3 구현 결정

- **NoteTracker와 MelodyMatcher는 분석 태스크가 아니라 `loop()`에서 돌린다.** 트리거가 메인 태스크에서 실행돼야 하고, 두 객체는 가벼워서(프레임당 수 µs) 31회/초 호출해도 부담이 없다. 결과 큐가 나르는 `FrameResult`에 시각(`t_ms`)과 `epoch`를 추가했다.
- **시각은 분석의 샘플 시계다** (`start()` 후 처리한 샘플 수 × 1000 / 샘플레이트). `loop()`가 늦어도 큐에서 한꺼번에 꺼낸 프레임의 간격이 틀어지지 않는다. `max_gap`, `cooldown`, `min_note_duration`, `release`는 모두 이 시계 기준이다.
- **`epoch`**: 분석 태스크가 `start()` 후 리셋을 처리할 때마다 올린다. `loop()`는 `epoch`가 바뀐 결과를 처음 받을 때 NoteTracker와 MelodyMatcher를 초기화한다. `stop()` 중에 큐에 남은 결과는 버리고, `stop()` 시점에도 두 객체를 초기화한다 (`history`는 유지하고 간격 제한이 있으면 재시작 후 첫 음부터 새로 쌓는다). `stop()`이나 `epoch` 변경 때 소리 나던 음이 있으면 `NoteTracker::flush`로 **`on_note_end`를 발생시키고 `note`/`voiced`를 비운다** (`loop()` 문맥). 모든 `on_note`에 짝이 되는 `on_note_end`가 보장된다.
- NoteTracker 입력은 프레임마다 (유성 여부, 소수 MIDI 번호, 레벨 dB, 시각)이다. 중앙값 필터(5프레임)는 유성 프레임만 쌓고, 유성 프레임이 `release` 이상 없으면 필터와 후보를 비운다. 음 길이(`duration_ms`)는 첫 안정 프레임부터 그 음에 속한 마지막 프레임까지다. `on_note`의 `t`는 확정 시각(최소 지속시간 경과 후)이다.
- 같은 음 반복(5장 6번): 레벨이 그 음의 최대값보다 `retrigger_db`(6 dB) 이상 떨어졌다가 최저값보다 6 dB 이상 오르면 note-off 후 note-on을 낸다. `retrigger_db`는 YAML에 노출하지 않는다 (필요하면 후속). 자연 감쇠(오르지 않는 하강)는 한 음으로 유지된다.
- `on_note` 변수 `x`는 `NoteEvent` (`midi`, `name` (std::string, `note_names` 반영), `frequency`, `cents`, `duration_ms`). `on_note_end`는 같은 구조체이고 `duration_ms`가 채워진다 (`frequency`와 `cents`는 직전 `on_note` 값). 실행 순서: `note`/`voiced`/`history` 퍼블리시 → `on_note` → `on_melody`.
- `on_melody`는 항목마다 `notes`, `match`, `merge_repeats`, `tolerance`(0–12 반음), `max_gap`, `cooldown`, `then`을 가진다. 패턴별 `id`는 넣지 않았다.
- `history`: 확정된 음의 이름을 공백으로 이은 문자열, 최근 16개. 선택 설정 `history.max_gap`(예: `1s`, 생략 시 제한 없음) 또는 `set_history_max_gap(ms)`으로 무음 간격을 제한한다. 이전 음의 마지막 프레임에서 다음 음의 첫 안정 프레임까지 제한을 초과하면 다음 음이 확정될 때부터 새로 쌓는다. 음이 확정될 때 바뀌면 퍼블리시하고 `reset_melody`가 비운다.

## 8. 스레딩과 메모리

| 항목 | 값 (추정) |
|---|---|
| 링버퍼 | 16 kHz 기준 2048 샘플 × 2 B = 4 KB |
| 분석 버퍼 | float N + 차분 버퍼 τmax ≈ 5 KB |
| 태스크 스택 | 4 KB (P2에서 high-water mark 측정) |
| 결과 큐 | 이벤트 16개 × 약 24 B |
| 합계 | 약 14 KB, 내부 SRAM |

- 마이크 콜백에서는 링버퍼에 쓰기만 한다. 버퍼가 가득 차면 오래된 데이터를 버리고 카운터를 올린다 (블록 금지).
- 분석 태스크는 낮은 우선순위(예: 2)로 둔다. 코어 지정은 하지 않고, Atom Echo에서 Wi-Fi나 SIP와 충돌하면 그때 검토한다.
- `stop()`이면 태스크는 대기 상태로 두고 마이크 소스만 멈춘다. 태스크를 매번 만들고 지우지 않는다.

### 8.1 마이크 공유

- voice_assistant, micro_wake_word, sip_client와 같은 마이크를 함께 쓸 수 있어야 한다. `MicrophoneSource`가 마이크 하나를 여러 소비자에게 나눠 준다.
- `passive` 옵션: `true`면 직접 마이크를 켜지 않고 다른 컴포넌트가 켰을 때만 듣는다. `microphone_source_to_code(config, passive=...)`로 `MicrophoneSource`에 그대로 넘긴다 (ESPHome 2026.7.4와 2026.12.1 모두 지원 확인). passive에서도 `start()`/`stop()`은 분석 쪽만 켜고 끄며 마이크는 건드리지 않는다 (`MicrophoneSource`가 무시한다). `auto_start`는 passive여도 분석을 시작한다. Voice PE에서는 micro_wake_word가 마이크를 상시 켜 두므로 추가 부하가 거의 없다.
- 통화 중이나 음성 비서가 동작할 때 멜로디 매칭을 잠시 끄려면 자동화에서 `pitch_detector.stop/start`를 쓴다 (예시를 README에 싣는다).

## 9. 테스트 계획

### 9.1 호스트 단위 테스트 (`tests/native/pitch_detector_dsp/`)

합성 신호로 DSP 코어를 검증한다. 하드웨어 없이 CI에서 돌린다.

| 항목 | 기준 (P1에서 확정) |
|---|---|
| 순수 사인 70 Hz – 3 kHz, 반음마다 (16 kHz) | 음 이름 100% 일치, 오차 ±10 cent 이내 |
| 같은 범위 (8 kHz, 1.5 kHz까지) | 음 이름 100% 일치 |
| 배음 신호 (톱니파, 기본음보다 배음이 큰 신호) | 옥타브 오류 없음 |
| 백색잡음, 무음 | 무성음 판정 |
| 사인 + 잡음 (SNR 10 dB) | 음 이름 일치 |
| 비브라토 (±30 cent, 5 Hz) | 음이 하나로 유지됨 (NoteTracker) |
| 음 사이 미끄러짐 | 중간 음이 따로 확정되지 않음 |
| 같은 음 반복 + 레벨 하강 | 두 개의 음으로 분리됨 |
| 패턴 파싱 (영문, 한글, #/b, 옥타브) | 올바른 MIDI 번호 (Python 단위 테스트 `tests/native/pitch_detector_config/test_melody_parse.py`) |
| 매칭 모드 3종, merge_repeats, max_gap, cooldown, 앞부분 다른 음 | 기대대로 매칭 또는 불일치 |

선택: 실제 휘파람·노래·리코더 WAV 녹음(짧은 클립)을 픽스처로 넣고 회귀 테스트한다. 녹음은 P4에서 하드웨어로 만든다.

### 9.2 설정 검증 테스트 (`tests/native/pitch_detector_config/`)

ui_sound_config와 같은 방식이다. 잘못된 음 이름, 짧은 패턴, 범위 역전(min > max), 지원하지 않는 샘플레이트를 거부하거나 경고하는지 확인한다.

### 9.3 빌드 테스트 (`tests/components/pitch_detector/`)

- `test.esp32-idf.yaml`: Atom Echo 구성 (PDM, 8 kHz와 함께 sip 없는 16 kHz)
- `test.esp32-s3-idf.yaml`: Voice PE 유사 구성 (32bit stereo, `channels: [1]`)
- 기존 `esphome.yml` 매트릭스가 자동으로 찾는다.

### 9.4 하드웨어 검증 (P4)

| 보드 | 확인 항목 |
|---|---|
| Atom Echo | 16 kHz와 8 kHz 각각 휘파람·노래·리코더 인식률, 분석 태스크 CPU 시간과 스택, 힙 여유, Wi-Fi·API 안정성 |
| Voice PE | 채널 0/1 중 어느 쪽이 정확한지, XMOS 처리의 영향, micro_wake_word와 동시 동작, 웨이크워드 인식률 저하 여부 |
| 공통 | 멜로디 패턴 10회 시도 성공률, TV나 음악을 틀어 둔 상태에서 1시간 동안 오작동 횟수 |

## 10. 작업 단계 (PR 단위)

레포의 단계별 작업 방식대로 진행한다. 구현 → 리뷰 → 수정을 must-fix가 0건이 될 때까지 반복하고, 단계마다 PR을 만들어 squash merge 한다.

| 단계 | 내용 | 산출물 | 완료 조건 |
|---|---|---|---|
| **P1** DSP 코어 | YIN, 음 변환, 전처리 | `components/pitch_detector/dsp_*`, `tests/native/pitch_detector_dsp/`, CI 워크플로 | 9.1의 검출 항목 통과 |
| **P2** ESPHome 연동 (**완료**) | 마이크 소스, 링버퍼, 분석 태스크, 센서·텍스트·바이너리 센서, start/stop 액션·`is_running` 컨디션, 스로틀. `on_note`/`on_note_end`는 NoteTracker가 필요하므로 P3로 이동 | `__init__.py`, 플랫폼 파일, `pitch_detector.*`, `automation.h`, `tests/components/pitch_detector/`, 설정 테스트 | ESP32·S3 빌드 통과, 설정 테스트 통과 |
| **P3** 음 확정과 멜로디 (**완료**) | NoteTracker, MelodyMatcher, `on_note`/`on_note_end`/`on_melody`, `history` 센서, `reset_melody` 액션, 한글 계이름 패턴 | `dsp_note_tracker.*`, `dsp_melody_matcher.*`, `melody.py`, `tests/native/pitch_detector_dsp/test_tracker_matcher.cpp`, `tests/native/pitch_detector_config/test_melody_parse.py`, 설정·빌드 테스트 추가 | 9.1의 추적·매칭 항목 통과, ESP32·S3 빌드 통과 |
| **P4** 하드웨어 검증과 문서 (**패키지 준비, 실측 대기**) | Atom Echo·Voice PE 실측, 기본값 조정, 예제 YAML, README, `components/README.md` 표, 루트 README | README, 예제, 필요 시 패키지 | 9.4 결과 기록, 이 문서의 12장 갱신 |

P1과 P3의 DSP 부분은 하드웨어 없이 진행할 수 있다. 하드웨어가 필요한 것은 P4뿐이다. 다만 P2 완료 후 간단한 실기 확인(로그로 음 이름이 나오는지)을 한 번 해 두면 P3 설계 위험이 줄어든다.

## 11. 결정 사항

### 11.1 확정 (2026-12-18 사용자 결정)

| 항목 | 결정 |
|---|---|
| 컴포넌트 이름 | `pitch_detector` |
| 첫 검증 보드 | Atom Echo 또는 Voice PE |
| 입력 음원 | 휘파람, 노래/허밍, 악기 모두 |
| 1차 범위 | 단음 검출 + 멜로디 매칭 (튜너 UI와 코드 인식은 후속) |
| D1 멜로디 매칭 기본 모드 | `relative` (조성 무관). `pitch_class`, `absolute`는 패턴별로 선택 |
| D2·D3 음 이름 표기 | 기본은 영문(`A4`). 패턴에는 한글 계이름(`도 레 미`)도 쓸 수 있고, 한 패턴 안에 영문과 한글을 섞어도 된다. 출력은 `note_names: solfege`로 `라4` 선택 |
| D4 연속 수치 센서 퍼블리시 | 500 ms 스로틀 (`publish_interval`로 조정). 음 이름·트리거는 즉시 |
| D5 프레임워크 | ESP-IDF 전용 |
| D6 샘플레이트 | 8 / 16 kHz 지원, 그 외는 경고 |
| D7 `passive` 옵션 | 제공 (기본 `false`) |
| D8 Atom Echo SIP 패키지의 8 kHz | 패키지는 그대로 두고 8 kHz 제약을 문서화 |
| D9 리듬 매칭 | 1차 제외 |

남은 미결 사항은 없다. 하드웨어 실측(9.4, 12장) 결과에 따라 기본값만 조정한다.

## 12. 위험 및 확인 항목

| 위험 | 영향 | 대응 |
|---|---|---|
| Voice PE XMOS 잡음 억제와 AGC | 휘파람이나 지속음을 잡음으로 보고 줄일 수 있음 | P4에서 채널 0/1을 비교한다. 둘 다 나쁘면 Voice PE는 "제한적 지원"으로 문서화 |
| PDM 마이크 저역 특성 (SPM1423) | 낮은 남성 음역(80–120 Hz)의 기본음이 약해서 옥타브 오류 | YIN 자체가 기본음이 약해도 주기로 판단하므로 비교적 강하다. 실측 후 `voice` 프리셋 하한 조정 |
| 8 kHz 고음 정확도 | 휘파람 인식률 저하 | 4.4 참고. `max_frequency` 자동 하향, 문서화 |
| 배경 소음, TV, 음악 | 멜로디 오작동 | 레벨 게이트, 신뢰도 임계값, 최소 5음 권장, cooldown, 1시간 오작동 측정 (9.4) |
| Atom Echo 메모리 (PSRAM 없음) | sip_client와 함께 쓰면 힙 부족 | 내부 SRAM 약 14 KB 예산. P2에서 힙 여유 측정 |
| CPU 점유 | Wi-Fi·API 지연, 오디오 끊김 | 낮은 우선순위 태스크, 프레임당 처리 시간 로그. 부족하면 FFT 자기상관으로 전환 |
| 로컬 ESPHome 버전 | 로컬 Python 환경은 2026.7.4. a2dp_speaker는 2026.12.1에서 빌드 확인 | CI 기준 버전으로 빌드한다. `passive` 인자는 2026.7.4와 2026.12.1 모두 있음 (P2에서 확인). `RingBuffer`는 `esphome/components/ring_buffer/`로 이동했고 `audio`가 자동 로드한다 |

## 13. 보안 관련 주의 (README에 명시)

멜로디는 옆에서 듣고 따라 할 수 있고, 녹음해서 다시 틀어도 통한다. **실제 현관문이나 금고의 단독 인증 수단으로 쓰지 않도록** README에 경고한다. 권장 용도는 방탈출 퍼즐, 장난감, 실내 조명이나 장치 제어, 다른 인증(NFC, 재실 감지 등)과의 조합이다.

## 14. 후속 과제 (범위 밖)

- LVGL 튜너 화면 패키지 (바늘, cent 게이지). lvgl_fx를 활용한다
- 크로마그램 기반 코드 인식
- 리듬 매칭, MIDI 이벤트 출력
- 학습 모드: 버튼을 누르고 연주하면 패턴을 저장 (NVS). 지금은 `history` 센서를 보고 YAML에 직접 적는다

## 15. 작업 현황 및 인계

| 날짜 | 내용 |
|---|---|
| 2026-12-18 | 실현 가능성 검토, 설계 문서 작성. 11.2의 제안 항목은 사용자 확인 대기 |
| 2026-12-18 | D2·D3 확정: 기본 영문 표기, 한글 계이름 패턴 매칭 지원 |
| 2026-12-18 | D1, D4–D9 추천안대로 확정. 설계 확정, 다음 작업은 P1 DSP 코어 |
| 2026-12-18 | P1 완료: `dsp_yin`, `dsp_note`, `dsp_preprocess`, 최소 `__init__.py` 골격, `tests/native/pitch_detector_dsp/`, CI 워크플로. 합성 신호 결과: 사인 16 kHz 최대 오차 6.3 cent (260/260 음 일치), 8 kHz 6.6 cent (212/212), 배음 18/18, 잡음 0/400 유성 판정, SNR 10 dB 180/180 (최대 12.2 cent). 호스트 프레임당 53 µs (16 kHz) / 12 µs (8 kHz). ESP32용 컴파일 확인. 다음은 P2 |
| 2026-12-18 | P2 완료: 설정 스키마(`microphone`, `source` 프리셋, 주파수·레벨·신뢰도·A4·음 이름·`auto_start`·`passive`·`publish_interval`), `sensor`/`text_sensor`/`binary_sensor` 플랫폼, `start`/`stop` 액션과 `is_running` 컨디션, 분석 태스크(링버퍼 → DC 제거 → 레벨 게이트 → YIN → 큐 → `loop()` 퍼블리시). 샘플레이트 8/16 kHz 외는 최종 검증에서 경고. 설정 테스트 `tests/native/pitch_detector_config/` 20건, ESP32(Atom Echo형)·ESP32-S3(Voice PE형) 빌드 통과 (ESP-IDF 5.5.5, 정적 RAM 22.9 KB / 51.6 KB, 플래시 225 KB / 253 KB — i2s·logger 포함 전체 펌웨어 기준). 힙 사용량, 스택 high-water mark, 프레임당 처리 시간은 실기 측정 필요(P4). `note`/`voiced`는 2프레임 디바운스 임시 구현, 다음은 P3 |
| 2026-12-18 | P3 완료: `dsp_note_tracker`(5프레임 중앙값, 히스테리시스, 최소 지속시간, release, 레벨 하강 재발동), `dsp_melody_matcher`(32음 링, 3모드, merge_repeats, tolerance, 패턴별 max_gap·cooldown), `melody.py`(영문·한글·혼합 패턴 파싱, 3음 미만 오류·5음 미만 경고), `on_note`/`on_note_end`/`on_melody`, `history`, `pitch_detector.reset_melody`, YAML 옵션 `min_note_duration`/`hysteresis`/`release`. 추적·매칭은 `loop()`에서 실행 (7.2). 테스트: 호스트 97건(비브라토 ±30 cent, 미끄러짐, 같은 음 반복, 3모드, merge, tolerance, max_gap, cooldown, 앞부분 다른 음), 파서 27건, 설정 44건. ESP32·S3 빌드 통과 (정적 RAM 23.7 KB / 52.3 KB, 플래시 234 KB / 261 KB). 다음은 P4 |
| 2026-12-18 | P4 테스트 패키지 준비: `packages/pitch_detector/atom_echo`(16 kHz PDM), `packages/pitch_detector/voice_pe`(XMOS `voice_kit` 유지, `pitch_mic_channel` 0/1). 센서·텍스트·바이너리 센서 전체, `min_level`·`confidence_threshold` 실시간 조정 number(`set_min_level`/`set_confidence_threshold`, 재부팅 후 복원), 시작/정지 스위치, `reset_melody` 버튼, 데모 `on_melody`(HA 이벤트 `esphome.pitch_melody` + LED 초록). 실기 측정은 사용자 대기 |
