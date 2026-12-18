# M5Stack Atom Echo — 음 높이 인식 / 멜로디 트리거 (P4 테스트)

[`pitch_detector`](../../../components/pitch_detector) 컴포넌트를 실제 마이크로 튜닝하고 검증하기 위한 테스트용 패키지입니다.
휘파람, 허밍, 악기 소리의 음 이름과 주파수, 신호 크기, 신뢰도를 Home Assistant와 로그에서 실시간으로 보고,
멜로디를 연주했을 때 `on_melody`가 동작하는지 확인합니다.

- 마이크: Atom Echo 내장 PDM 마이크 (SPM1423), **16 kHz**
- PSRAM이 없으므로 스피커, 미디어 플레이어, SIP는 넣지 않았습니다.

> **SIP 패키지와의 차이**: [`sip/atom_echo`](../../sip/atom_echo)는 통화용 G.711에 맞춰 마이크를 8 kHz로 씁니다.
> 이 패키지는 16 kHz입니다. 8 kHz에서는 나이퀴스트가 4 kHz라 휘파람 같은 고음의 배음과 정확도가 떨어지기 때문입니다
> (DESIGN 4.4). 8 kHz도 지원하므로 두 값을 비교하려면 `sample_rate`만 바꿔서 다시 빌드하면 됩니다.

## 설정

```yaml
substitutions:
  name: "esp-atom-echo-pitch"
  friendly_name: "Atom Echo Pitch"
  pitch_source: "whistle"                # whistle | voice | instrument | any
  pitch_melody: "E D C D E E E"          # 한글 계이름도 가능: "미 레 도 레 미 미 미"

packages:
  remote:
    refresh: always
    url: https://github.com/eigger/espcomponents
    ref: master
    files:
      - packages/device_base.yaml
      - packages/esp32.yaml
      - packages/pitch_detector/atom_echo/atom_echo.yaml
```

`secrets.yaml`에는 `wifi_ssid`, `wifi_password`, `ota_password`가 필요합니다.

### 치환값 (substitutions)

| 키 | 기본값 | 설명 |
|---|---|---|
| `pitch_source` | `any` | 음원 프리셋. 주파수 범위, 최소 음 길이, 히스테리시스 기본값이 바뀝니다 |
| `pitch_melody` | `E D C D E E E` | 데모 멜로디. 영문(`C#4`, `Bb3`) 또는 한글(`도 레 미`) |
| `pitch_melody_match` | `relative` | `relative` (음정 간격만, 키 무관) / `pitch_class` (음 이름만, 옥타브 무관) / `absolute` |
| `pitch_min_level` | `-50` | 레벨 게이트 초기값 (dBFS). 이보다 작은 소리는 무시합니다 |
| `pitch_confidence` | `0.85` | 신뢰도 임계값 초기값 |
| `pitch_history_max_gap` | `1.0` | 최근 음을 이어 붙일 최대 무음 시간(초). 최초 설정값 |
| `pitch_publish_interval` | `250ms` | 주파수, cent, 신뢰도, 레벨 센서 갱신 간격 |

## 엔티티

| 엔티티 | 설명 |
|---|---|
| `Note` | 확정된 음 이름 (`A4`), 무음이면 빈 문자열 |
| `Recent notes` | 최근 확정된 음 (`E D C D E`). 멜로디 패턴을 정할 때 이 값을 보고 YAML에 적습니다 |
| `Recent notes max gap` (설정) | 0.1~10초, 0.1초 단위. 변경 즉시 적용되며 재부팅 후에도 유지 |
| `Note playing` | 음이 나고 있는지 |
| `Pitch` / `Pitch cents` | 주파수(Hz)와 가장 가까운 음과의 차이(cent) |
| `Pitch confidence` (진단) | YIN 신뢰도 0..1 |
| `Mic level` (진단) | 마이크 입력 크기 (dBFS). `min_level` 설정의 기준 |
| `Pitch min level`, `Pitch confidence threshold` (설정) | **재플래시 없이** 실시간 조정. 재부팅 후에도 유지 |
| `Pitch detection` | 분석 시작/정지 스위치 (재부팅 후에도 유지) |
| `Reset melody` | 최근 음과 매처 기록 초기화. 본체 버튼도 같은 동작 |
| `LED` | SK6812 (기본 숨김) |

`Recent notes`는 마지막 음이 끝난 뒤에도 최대 16개 음을 그대로 표시합니다.
기본 설정에서는 1초 이내에 다음 음이 시작되면 이어 붙이고, 1초를 넘기면 다음 음이 확정될 때 그 음부터 새로 표시합니다.
Home Assistant의 `Recent notes max gap`을 바꿔도 `on_melody.max_gap`(2초)은 그대로입니다.

실시간 조정은 `PitchDetector::set_min_level()`과 `set_confidence_threshold()`를 호출합니다. 분석 태스크가 프레임마다
읽는 32비트 float이고 ESP32에서 쓰기는 원자적이라 별도 잠금 없이 사용합니다. 값은 부팅 시 `on_boot`에서 다시 적용합니다.

## LED

| 상태 | 표시 |
|---|---|
| 음이 나는 중 | 파랑 (어둡게) |
| 데모 멜로디 일치 | 초록 1초 |

멜로디가 일치하면 Home Assistant 이벤트 `esphome.pitch_melody` (`data.device`: 장치 이름)도 발생합니다.
Developer Tools > Events에서 `esphome.pitch_melody`를 구독해 확인하세요.

## 로그

기본 로그 레벨은 `DEBUG`이고 음이 바뀔 때마다 한 줄이 나옵니다. 프레임 수, 드롭 수, 프레임당 최대 처리 시간(µs),
태스크 스택 여유(B)는 `pitch_detector`만 `VERBOSE`로 올리면 10초마다 나옵니다.

```yaml
logger:
  logs:
    pitch_detector: VERBOSE
```

## 튜닝 팁

1. 소리를 내면서 `Mic level`을 봅니다. 조용할 때 값보다 약 10 dB 높게 `Pitch min level`을 정합니다.
2. 신뢰도가 자주 임계값 근처에서 흔들리면 `Pitch confidence threshold`를 낮추거나(0.7–0.8), 오검출이 많으면 올립니다.
3. 멜로디가 안 맞으면 같은 멜로디를 연주하면서 `Recent notes`를 보고 어떤 음이 빠지거나 추가되는지 확인합니다.
   `pitch_melody_match: pitch_class`나 YAML의 `tolerance`로 완화할 수 있습니다.
4. 음원에 맞는 `pitch_source`를 고르세요. 휘파람은 `whistle`, 노래·허밍은 `voice`, 악기는 `instrument`.

## P4 테스트 체크리스트

DESIGN 9.4 기준입니다. 결과는 DESIGN 12장에 기록합니다.

| 확인 항목 | 보는 곳 |
|---|---|
| 16 kHz와 8 kHz 각각에서 휘파람·노래·리코더 인식률 | `Note`, `Pitch cents`, 로그의 note 줄 |
| 분석 태스크 CPU 시간 | VERBOSE 로그의 max µs (프레임 간격 32 ms 대비 여유) |
| 태스크 스택 여유 | VERBOSE 로그의 stack free |
| 힙 여유 | 로그 / `debug` 컴포넌트 (필요하면 추가) |
| Wi-Fi, API 안정성 | `Status`, `WiFi signal`, 연결 끊김 로그. 드롭(drops) 경고가 없는지 |
| 멜로디 패턴 10회 시도 성공률 | `esphome.pitch_melody` 이벤트 횟수 |
| TV나 음악을 틀어 둔 상태 1시간 오작동 횟수 | `esphome.pitch_melody` 이벤트 (의도치 않은 발생) |

나중 단계: Voice PE에서 `micro_wake_word`와의 동시 동작은 [`voice_pe`](../voice_pe) 패키지에서 확인합니다 (DESIGN 9.4).
Atom Echo는 PSRAM이 없어 `sip_client`와 함께 쓰기는 어렵습니다 (DESIGN 12).

## 보안 주의

멜로디는 옆에서 듣고 따라 할 수 있고, 녹음해서 다시 틀어도 통합니다. **실제 현관문이나 금고의 단독 인증 수단으로 쓰지 마세요.**
권장 용도는 방탈출 퍼즐, 장난감, 실내 조명이나 장치 제어, 또는 다른 인증(NFC, 재실 감지 등)과의 조합입니다.
