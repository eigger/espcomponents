# Home Assistant Voice PE — 음 높이 인식 / 멜로디 트리거 (P4 테스트)

[`pitch_detector`](../../../components/pitch_detector) 컴포넌트를 [Home Assistant Voice PE](https://www.home-assistant.io/voice-pe/)의
마이크로 튜닝하고 검증하기 위한 테스트용 패키지입니다. 휘파람, 허밍, 악기 소리의 음 이름, 주파수, 신호 크기, 신뢰도를
Home Assistant와 로그에서 보고, 멜로디를 연주했을 때 `on_melody`가 동작하는지 확인합니다.

- 마이크: XMOS XU316 오디오 프런트엔드가 내보내는 I2S 스테레오 (32비트, 16 kHz). 컴포넌트가 16비트 모노로 변환해 사용합니다.
- 이 패키지는 **테스트에 집중하려고 음성 비서, 웨이크워드, 미디어 플레이어, 스피커, SIP를 뺐습니다.** 기본 펌웨어를 대체하므로
  테스트 후 일반 펌웨어나 [`sip/voice_pe`](../../sip/voice_pe)로 되돌려 플래시하세요.

## 설정

```yaml
substitutions:
  name: "esp-voice-pe-pitch"
  friendly_name: "Voice PE Pitch"
  pitch_source: "whistle"                # whistle | voice | instrument | any
  pitch_melody: "E D C D E E E"          # 한글 계이름도 가능: "미 레 도 레 미 미 미"
  pitch_mic_channel: "1"                 # XMOS 출력 채널 0 또는 1

packages:
  remote:
    refresh: always
    url: https://github.com/eigger/espcomponents
    ref: master
    files:
      - packages/device_base.yaml
      - packages/esp32.yaml
      - packages/pitch_detector/voice_pe/voice_pe.yaml
```

`secrets.yaml`에는 `wifi_ssid`, `wifi_password`, `ota_password`가 필요합니다.

### 치환값 (substitutions)

| 키 | 기본값 | 설명 |
|---|---|---|
| `pitch_mic_channel` | `1` | XMOS 스테레오 출력 중 분석할 채널 (아래 참고) |
| `pitch_source` | `any` | 음원 프리셋 (`whistle` / `voice` / `instrument` / `any`) |
| `pitch_melody` | `E D C D E E E` | 데모 멜로디. 영문 또는 한글 계이름 |
| `pitch_melody_match` | `relative` | `relative` / `pitch_class` / `absolute` |
| `pitch_min_level` | `-50` | 레벨 게이트 초기값 (dBFS) |
| `pitch_confidence` | `0.85` | 신뢰도 임계값 초기값 |
| `pitch_publish_interval` | `250ms` | 센서 갱신 간격 |

### 채널 0과 1

XMOS는 두 채널에 서로 다른 처리를 합니다 (`voice_kit` 기본값: 채널 0은 `AGC`, 채널 1은 `NS` 잡음 억제).
웨이크워드는 채널 1을 쓰지만 **휘파람이나 지속음은 잡음으로 보고 깎일 수 있습니다** (DESIGN 12).
`pitch_mic_channel`을 `1`과 `0`으로 각각 플래시해 같은 소리로 비교하세요. 판단 기준은 `Pitch confidence`,
`Note playing` 유지 시간, `Recent notes` 정확도입니다. 둘 다 나쁘면 Voice PE는 제한적 지원으로 문서화합니다.

## 빼지 않은 것과 뺀 것

| 항목 | 상태 | 이유 |
|---|---|---|
| `voice_kit` (XMOS 부팅, 펌웨어 확인) | 유지 | XMOS가 I2S 마스터라 이것 없이는 마이크 클럭이 나오지 않습니다 |
| 내부 I2C (GPIO5/6), PSRAM(octal), 16MB 플래시 | 유지 | 하드웨어 부팅에 필요하고 이후 `micro_wake_word` 동시 테스트와 같은 조건 |
| LED 링 전원(GPIO45)과 WS2812 12개 | 유지 | 멜로디 일치 표시용 |
| 센터 버튼 | 최소 | 누르면 `reset_melody` |
| 음성 비서, 웨이크워드, 미디어 플레이어, 스피커, DAC, 믹서, sendspin, 다이얼, 하드웨어 음소거 스위치, SIP | 제외 | 테스트 집중. 아래 `micro_wake_word` 동시 테스트는 다음 단계 |

본체 옆면의 하드웨어 음소거 스위치는 마이크 입력을 막으므로 테스트 중에는 끈 상태로 두세요.

## 엔티티

[`atom_echo`](../atom_echo) 패키지와 같습니다: `Note`, `Recent notes`, `Note playing`, `Pitch`, `Pitch cents`,
`Pitch confidence`(진단), `Mic level`(진단), 실시간 조정 `Pitch min level` / `Pitch confidence threshold`,
`Pitch detection` 스위치, `Reset melody` 버튼, `LED ring`(기본 숨김).
실시간 조정은 재플래시 없이 `set_min_level()` / `set_confidence_threshold()`를 호출하고 재부팅 후에도 유지됩니다.

멜로디가 일치하면 LED 링이 1초간 초록으로 켜지고 Home Assistant 이벤트 `esphome.pitch_melody`
(`data.device`: 장치 이름)가 발생합니다. 음이 나는 동안은 링이 어두운 파랑입니다.

## 로그

기본 로그 레벨은 `DEBUG`입니다. 프레임 수, 드롭 수, 최대 처리 시간(µs), 태스크 스택 여유(B)는 다음 설정으로 10초마다 나옵니다.

```yaml
logger:
  logs:
    pitch_detector: VERBOSE
```

## P4 테스트 체크리스트

DESIGN 9.4 기준입니다. 결과는 DESIGN 12장에 기록합니다.

| 확인 항목 | 보는 곳 |
|---|---|
| 채널 0과 1 중 어느 쪽이 정확한가 | `pitch_mic_channel`을 바꿔 플래시하고 `Pitch confidence`, `Note`, `Recent notes` 비교 |
| XMOS 처리의 영향 (휘파람이 깎이는가) | 같은 소리에서 `Mic level`과 `Note playing` 유지 시간 |
| 분석 태스크 CPU 시간, 스택 | VERBOSE 로그의 max µs, stack free |
| Wi-Fi, API 안정성, 드롭 | 연결 끊김 로그, drops 경고 |
| 멜로디 패턴 10회 시도 성공률 | `esphome.pitch_melody` 이벤트 횟수 |
| TV나 음악을 틀어 둔 상태 1시간 오작동 횟수 | `esphome.pitch_melody` 이벤트 |

### 다음 단계: micro_wake_word와 동시 동작

이 패키지에는 웨이크워드가 없습니다. 동시 동작 테스트는 [`sip/voice_pe`](../../sip/voice_pe)처럼 `micro_wake_word`가
있는 구성에 `pitch_detector`를 `passive: true`로 추가해서 진행합니다 (DESIGN 8.1, 9.4). 웨이크워드가 마이크를 상시 켜 두므로
추가 부하는 거의 없어야 하고, 웨이크워드 인식률 저하 여부를 확인합니다.

## 보안 주의

멜로디는 옆에서 듣고 따라 할 수 있고, 녹음해서 다시 틀어도 통합니다. **실제 현관문이나 금고의 단독 인증 수단으로 쓰지 마세요.**
권장 용도는 방탈출 퍼즐, 장난감, 실내 조명이나 장치 제어, 또는 다른 인증(NFC, 재실 감지 등)과의 조합입니다.
