# a2dp_speaker 설계 문서

> 상태: **experimental — 2단계 구현이 master에 머지됨(#388), 하드웨어 미검증.**
> 다음 할 일은 [12. 작업 현황 및 인계](#12-작업-현황-및-인계), 정식으로 내놓는 조건은 [9.1 정식 전환 체크리스트](#91-정식-전환-체크리스트)를 본다.
> 사용자용 설명은 [README.md](README.md)이고, 이 문서는 설계 기록과 인계 문서다. 정식 전환 때 삭제한다.

## 1. 목표

ESP32를 블루투스 스피커에 A2DP Source로 연결해서 Home Assistant에 `media_player`로 노출한다.
HA에서 TTS 안내와 음악(Music Assistant 포함)을 이 스피커로 재생하는 것이 목적이다.

### 범위

- 포함: A2DP Source 연결과 페어링, PCM 스트리밍, 재생 시 연결(on-demand), idle 시 연결 해제, 자동 재연결, 상태 노출
- 제외 (1차): AVRCP 볼륨 연동, 스피커 버튼 이벤트, 멀티룸 동기화, SBC 이외 코덱

### 핵심 결정

- **ESPHome 공식 `media_player: platform: speaker`를 그대로 쓴다.** 디코드(MP3/FLAC/WAV), 믹서, announcement 덕킹, 볼륨, HA 연동은 모두 공식 컴포넌트가 처리한다.
- **이 컴포넌트는 `speaker::Speaker` 플랫폼 하나만 구현한다.** 출력 장치가 I2S 대신 A2DP라는 점만 다르다. (레포의 `sip_client`, `ui_sound`가 이미 `speaker::Speaker`를 사용한다.)
- **기본 연결 정책은 "재생할 때 연결"이다.** 상시 연결은 옵션으로 둔다.

## 2. 하드웨어 및 플랫폼 제약

| 항목 | 내용 |
|---|---|
| 칩 | **기본 ESP32 전용.** S3/C3/C6/H2는 Classic BT가 없어 A2DP 불가. Python 검증에서 다른 variant는 에러 처리한다. |
| 보드 | **PSRAM 강력 권장** (ESP32-WROVER 계열, `psram:` 설정). BT Classic 스택 + WiFi + API + 디코더 + 오디오 버퍼가 내부 SRAM을 나눠 쓴다. PSRAM이 없으면 경고만 내고 허용하며, `buffer_duration` 기본값을 200ms로 줄인다. 빌드 추정상 메모리가 빠듯하다 (12.7). |
| 프레임워크 | ESP-IDF (ESPHome 2026.12.1 = ESP-IDF 6.1.1에서 빌드 확인). |
| 무선 공존 | WiFi와 BT가 하나의 RF를 시간 분할로 공유. 스트리밍 수신(WiFi)과 송신(BT)이 동시에 일어나므로 PoC에서 끊김 여부를 가장 먼저 확인해야 한다. |
| 충돌 컴포넌트 | `esp32_ble`, `esp32_ble_tracker`, `esp32_ble_client`, `esp32_ble_server`, `ble_client`, `bluetooth_proxy`. BLE 전용으로 라디오를 설정하므로 동시 사용 불가. 설정 검증에서 막는다. |
| Wi-Fi 절전 | `power_save_mode: none` 불가. ESP-IDF가 Wi-Fi와 BT를 함께 쓸 때 modem sleep을 요구한다. 레포의 `packages/device_base.yaml`은 `none`이므로 이 기기에는 그대로 쓸 수 없다. 설정 검증에서 막는다. |
| 오디오 포맷 | A2DP SBC: 44.1kHz / 16bit / stereo 고정. |

## 3. 구조

```
HA (TTS / Music Assistant)
   │  media URL (HA ffmpeg proxy가 FLAC 44.1kHz/stereo로 변환)
   ▼
media_player: platform: speaker        ESPHome 공식
   │  speaker::Speaker::play(data, len, ticks)
   ▼
speaker: platform: a2dp_speaker        ★ 이 컴포넌트
   │  PSRAM 링버퍼 (소프트웨어 볼륨/뮤트 적용)
   ▼
A2DP data callback (BT 태스크가 pull)
   │  링버퍼에서 읽기, 부족하면 무음
   ▼
Bluedroid SBC 인코더 → 블루투스 스피커
```

미디어 플레이어 쪽 권장 설정: `sample_rate: 44100`, `num_channels: 2`, `format: FLAC`.
HA가 변환해서 보내므로 ESP는 리샘플링 없이 디코드만 한다.

## 4. 연결 정책

### 4.1 기본: 재생할 때 연결 (on-demand)

```
start()/play() 요청
  → 미연결이면 연결 시도 (2~5초)
  → 연결되면 스트림 시작 (MEDIA_CTRL START)
  → 프리롤 무음 (기본 800ms: 스피커 연결음, 앰프 기상 시간 흡수)
  → 링버퍼 데이터 송출
재생 종료 (stop / finish 후 버퍼 소진)
  → 스트림 일시정지 (MEDIA_CTRL SUSPEND)
  → idle_disconnect 경과 시 연결 해제
```

- 연결 중에도 `play()`는 링버퍼에 데이터를 받는다. 링버퍼가 차면 `ticks_to_wait`만큼 블록해서 파이프라인을 자연스럽게 멈춘다. → **TTS 앞부분이 잘리지 않고 시작만 늦어진다.**
- idle 타임아웃 안에 다음 재생 요청이 오면 연결이 살아 있으므로 바로 재생된다.
- 재생 후 연결을 놓아 주므로 평소에는 휴대폰 등 다른 기기가 스피커를 쓸 수 있다.

### 4.2 연결 실패 처리

스피커가 꺼져 있으면(자동 꺼짐, 배터리 소진) ESP는 깨울 수 없다.

- `connect_timeout` 안에 연결되지 않으면 **링버퍼와 이후 `play()` 데이터를 버린다(소비하고 폐기).** 파이프라인이 블록된 채 남지 않고 정상 종료되어 미디어 플레이어가 "playing"에 갇히지 않는다.
- `on_connect_failed` 트리거로 알린다 (상태는 `is_connected()`, `get_link_state()`로 템플릿 센서를 만들어 노출, `examples/poc.yaml` 참고).

### 4.3 옵션: 상시 연결 (keep_alive)

| 값 | 동작 | 장점 | 비용 |
|---|---|---|---|
| `none` (기본) | 4.1 그대로 | 단순, 스피커/휴대폰 자유 | 재생 시작 2~5초 지연 |
| `link` | 연결 유지, 스트림은 재생 시에만 | 시작 지연 0.3~1초 | 스피커가 무음 상태로 오래 있으면 꺼질 수 있음 |
| `stream` | 재생 안 할 때도 무음 송출 | 시작 지연 거의 0, 자동 꺼짐 대부분 방지 | 배터리 스피커 방전, WiFi 공존 부하 상시 |

- `keep_alive_dither: true`: 완전한 무음(0값)을 감지해서 꺼지는 스피커 대응. 약 -80dB 수준의 노이즈를 섞는다.
- `link`/`stream`에서는 연결이 끊기면 `reconnect_interval`마다 재연결을 시도한다.
- 스피커가 켜질 때 마지막 기기로 스스로 연결해 오는 경우(incoming connection)도 받아 준다.

## 5. 상태 머신

```
            ┌──────────── disconnect / 실패 ─────────────┐
            ▼                                             │
 IDLE ── 재생 요청/keep_alive ──► CONNECTING ── 성공 ──► CONNECTED ── start ──► STARTING ──► STREAMING
  ▲            │                                          ▲   │                               │
  │       connect_timeout                                 │   └── idle_disconnect ──► DISCONNECTING ──► IDLE
  │            ▼                                          │                                   │
  └────── FAILED (데이터 폐기, 트리거)                       └────────── stop/finish ── SUSPEND ◄─┘
```

- BT 콜백(GAP/A2DP)은 BT 태스크에서 오므로 상태 변경은 이벤트 큐로 넘겨 `loop()`에서 처리한다.
- data callback은 BT 태스크의 실시간 경로이므로 링버퍼 읽기와 무음 채우기만 한다 (락/로그/할당 금지).

## 6. 설정 스키마 (목표 설계)

> 이 절은 **3단계까지 포함한 목표 설계**다. 구현된 옵션과 액션은 [README.md](README.md)가 기준이다.
> 현재 구현과의 차이: `address`가 **필수**이고, `name` 매칭과 아래 엔티티(scan/select/register/forget),
> `a2dp_speaker.scan`/`register`/`forget` 액션은 아직 없다 (3단계).
> 설계에 없었는데 추가로 구현된 것: `timeout`, `log_stats_interval`, 조건 `a2dp_speaker.is_connected`.

```yaml
external_components:
  - source: github://eigger/espcomponents@master
    components: [ a2dp_speaker ]

esp32:
  board: esp-wrover-kit
  framework:
    type: esp-idf

psram:

speaker:
  - platform: a2dp_speaker
    id: bt_speaker
    address: "AA:BB:CC:DD:EE:FF"   # 또는 name: "JBL Flip 5" (처음 discovery 시 이름으로 매칭)
    device_name: "ESPHome Audio"   # ESP32가 BT에 보이는 이름
    connect_timeout: 8s
    idle_disconnect: 60s           # keep_alive: none 일 때만 의미
    preroll: 800ms
    keep_alive: none               # none | link | stream
    keep_alive_dither: false
    reconnect_interval: 15s
    buffer_duration: 1s            # PSRAM 링버퍼 길이
    on_connected:
      - logger.log: "BT speaker connected"
    on_disconnected:
      - logger.log: "BT speaker disconnected"
    on_connect_failed:
      - logger.log: "BT speaker connect failed"

media_player:
  - platform: speaker
    name: "BT Speaker"
    announcement_pipeline:        # 파이프라인 하나만, a2dp_speaker에 직접 연결 (권장 구성)
      speaker: bt_speaker
      format: FLAC
      sample_rate: 44100
      num_channels: 2
```

> 파이프라인 구성은 확정됐다: **announcement_pipeline 하나를 a2dp_speaker에 직접 연결**하는 것이 권장 구성이다.
> 미디어 플레이어가 TTS와 음악을 모두 이 파이프라인으로 재생하고, 연결을 시간 제한 없이 기다린다.
> 두 파이프라인을 `mixer`로 섞는 구성도 되지만 `keep_alive: link`가 필요하다. mixer 소스는 파이프라인이 끝난 뒤
> 약 5초 안에 오디오가 재생되지 않으면 출력 speaker를 강제로 `stop()`해서, 연결부터 하면 짧은 TTS가 잘린다 (12.5 M4).

`address`와 `name`은 모두 선택 항목이다. 둘 다 없으면 HA에서 검색해서 등록한다 (6.1).
HA에서 등록한 기기는 preferences에 저장되고 YAML 값보다 우선한다.

### 노출 엔티티 (선택)

| 엔티티 | 내용 |
|---|---|
| `binary_sensor` connected | A2DP 연결 여부 |
| `text_sensor` state | idle / connecting / connected / streaming / failed / scanning |
| `text_sensor` peer | 등록된 기기 이름/주소 |
| `button` scan | 주변 스피커 검색 (6.1) |
| `select` discovered | 검색된 스피커 목록에서 선택 (6.1) |
| `button` register | 선택한 스피커를 페어링하고 등록 |
| `button` connect / disconnect | 수동 연결/해제 |
| `button` forget | 등록 해제 (preferences + NVS 본딩 삭제) |

### 액션

- `a2dp_speaker.scan`, `a2dp_speaker.register` (address), `a2dp_speaker.connect`, `a2dp_speaker.disconnect`, `a2dp_speaker.forget`

### 6.1 HA에서 검색/등록 (블루투스 프록시와 비교)

**결론: 블루투스 프록시처럼 HA의 블루투스 화면에 스피커가 자동으로 뜨는 방식은 불가능하다. 대신 ESPHome 엔티티(버튼 + select)로 HA 대시보드에서 검색하고 등록하는 방식은 가능하다.**

#### 블루투스 프록시 방식이 안 되는 이유

- 블루투스 프록시는 BLE 광고 패킷을 HA로 넘기고, HA의 `bluetooth` 통합과 각 기기 통합(SwitchBot 등)이 그 패킷을 해석한다.
- HA의 `bluetooth` 통합은 **BLE 전용**이다. Classic BT(BR/EDR) 기기 검색, 페어링, A2DP라는 개념이 없다.
- 따라서 "HA 설정 → 기기 발견됨 → 추가" 흐름을 만들려면 HA 코어나 별도 HA 통합(HACS)을 개발해야 한다. ESPHome 컴포넌트 범위를 벗어나므로 제외한다.

#### 채택 방식: ESPHome 엔티티로 검색 → 선택 → 등록

```
[스피커를 페어링 모드로 전환]
HA 대시보드: "스피커 검색" 버튼
  → ESP32가 GAP inquiry 약 10초 (state = scanning)
  → 오디오 기기만 필터링: CoD major class = Audio/Video, 또는 service class에 Rendering/Audio 비트
  → 이름이 EIR에 없으면 remote name request로 조회
  → "검색된 스피커" select 옵션 갱신: "JBL Flip 5 (AA:BB:CC:DD:EE:FF)"
HA 대시보드: select에서 스피커 선택 → "등록" 버튼
  → 연결 + SSP 페어링 (Just Works)
  → 성공하면 주소를 preferences에 저장, peer 센서 갱신
  → 이후 재생 요청 시 이 기기로 연결
```

- **스피커가 페어링 모드여야 검색된다.** 이미 다른 기기와 페어링된 스피커는 보통 검색 응답을 하지 않는다.
- 검색(inquiry) 동안은 WiFi 공존 부하가 커진다. 재생 중에는 검색을 막는다.
- 등록 기기는 1대로 한다. 여러 대 등록과 전환은 추후 검토한다.

#### 제약: select 옵션 갱신이 HA에 바로 반영되지 않음

- ESPHome `SelectTraits::set_options()`로 런타임에 옵션을 바꿀 수는 있다 (LVGL select도 이렇게 한다).
- 하지만 HA는 select 옵션을 **API 연결 시점(ListEntities)에만** 받는다. 검색 후 옵션이 바뀌어도 HA 화면에는 재연결 전까지 이전 목록이 보인다.
- 대응 후보 (PoC에서 확정):
  1. 검색이 끝나면 API 연결을 끊어서 HA가 재연결하며 목록을 다시 받게 한다. HA ESPHome 통합이 재연결 때 엔티티 정보를 갱신하는지, 그리고 ESPHome에서 연결을 안전하게 끊는 방법이 있는지 확인이 필요하다.
  2. select를 쓰지 않는 방식: 검색 결과를 `text_sensor`로 보여 주고 (`1: JBL Flip 5 (AA:..) / 2: ...`), 고정 옵션 select(`1`~`8`)나 `number`로 번호를 고른 뒤 "등록" 버튼을 누른다. 표준 동작만 쓰므로 안정적이지만 덜 깔끔하다.
  3. HA 스크립트용: `api.respond`를 쓰는 응답형 API 액션(ESPHome 2026.x 지원)으로 `scan` 결과를 JSON 목록으로 돌려준다. 검색이 약 10초 걸리므로 액션 안에서 완료를 기다린 뒤 응답할 수 있는지 확인해야 한다.
- 기본은 1번을 목표로 하고, 안 되면 2번으로 간다. 3번은 자동화용으로 함께 제공한다.

## 7. 구현 메모

### 7.1 sdkconfig

구현됨 (`speaker.py`의 `to_code`):

```
esp32.request_bluetooth()                 # IDF `bt` 컴포넌트는 ESPHome에서 기본 제외 → 이걸 호출해야 헤더/링크가 된다
esp32.request_software_coexistence()      # wifi가 있을 때 (CONFIG_ESP_COEX_SW_COEXIST_ENABLE)
CONFIG_BT_ENABLED=y
CONFIG_BT_BLUEDROID_ENABLED=y
CONFIG_BT_CLASSIC_ENABLED=y
CONFIG_BT_A2DP_ENABLE=y
CONFIG_BT_BLE_ENABLED=n
CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY=y (BLE_ONLY/BTDM=n)
CONFIG_BT_ALLOCATION_FROM_SPIRAM_FIRST=y  # psram: 이 있을 때만
```

- ESP-IDF 6에는 `CONFIG_BT_SSP_ENABLED`가 없다. SSP는 런타임 설정(`esp_bluedroid_config_t.ssp_en = true`)으로 켠다.
- AVRCP는 IDF 기본값(켜짐)을 그대로 둔다. 일부 스피커 호환성 때문. 메모리가 부족하면 끄는 것을 검토.
- `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`는 아직 넣지 않았다. 하드웨어에서 내부 RAM이 부족할 때 검토.

### 7.2 ESP-IDF API 흐름

1. `esp_bt_controller_mem_release(ESP_BT_MODE_BLE)` → controller init/enable (`ESP_BT_MODE_CLASSIC_BT`)
2. `esp_bluedroid_init()` / `esp_bluedroid_enable()`
3. `esp_bt_gap_register_callback()`, `esp_bt_gap_set_device_name()`, SSP IO capability = NoInputNoOutput (Just Works)
4. `esp_a2d_register_callback()`, `esp_a2d_source_register_data_callback()`, `esp_a2d_source_init()`
5. 연결: `esp_a2d_source_connect(bda)` / 해제: `esp_a2d_source_disconnect(bda)`
6. 스트림: `esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY)` → `START` / `SUSPEND`
7. 페어링(이름 매칭): `esp_bt_gap_start_discovery()` → `ESP_BT_GAP_DISC_RES_EVT`에서 EIR 이름 비교 → 연결

> ESP-IDF 6.1.1 확인 결과: `esp_a2d_source_register_data_callback()`과 `int32_t (*)(uint8_t *buf, int32_t len)` 콜백은
> `esp_a2dp_legacy_api.h`로 옮겨졌지만 그대로 동작한다 (내부 SBC 코덱 사용 시). 새 API(`esp_a2d_source_audio_data_send`)는
> `CONFIG_BT_A2DP_USE_EXTERNAL_CODEC=y`가 필요하다. 이후 IDF에서 legacy API가 빠지면 이쪽으로 옮겨야 한다.
> 1~6번은 구현됨, 7번(검색/페어링 UI)은 3단계에서 구현 예정.

### 7.3 speaker::Speaker 구현 포인트

| 메서드 | 구현된 동작 |
|---|---|
| 포맷 | Python에서 `sample_rate=44100`, `num_channels=2`, `bits_per_sample=16`을 config에 기록하고 stream limits로 고정. 앞단 mixer가 이 값을 상속한다 (mixer는 출력 speaker의 `sample_rate` 키가 없으면 검증 실패). |
| `start()` | 아무 태스크에서 호출 가능. `STARTING` + `start_requested_` 플래그만 세우고, `loop()`이 `RUNNING`으로 바꾸며 연결을 시작한다. |
| `play(data, len, ticks)` | `RUNNING`이 아니면 `ticks`만큼 기다린 뒤 0 반환 (I2S speaker와 같은 방식). `discard_`면 폐기하고 `len` 반환. 아니면 링버퍼에 `write_without_replacement` (가득 차면 블록 = 연결 대기 중 백프레셔). |
| `stop()` | 즉시 `STOPPED`, 링버퍼 비움. 스트림 SUSPEND는 `update_link_()`가 처리. |
| `finish()` | `finishing_` 플래그. 링버퍼가 비거나 `discard_`면 `loop()`이 `STOPPED`로 바꾼다. |
| `has_buffered_data()` | 링버퍼 잔량 > 0 |
| `set_volume()` / `set_mute_state()` | 소프트웨어 볼륨. -50dB~0dB 선형(dB) 매핑 → Q15 계수(atomic), data callback에서 곱한다. |
| 링버퍼 | `setup()`에서 한 번 할당하고 계속 유지 (PSRAM 우선). data callback과 수명 경쟁을 피하기 위해 재할당하지 않는다. |
| `audio_output_callback_` | data callback(BTC 태스크)에서 실제 오디오 프레임 수로 호출. I2S speaker도 자기 태스크에서 호출하므로 같은 계약. |

### 7.4 본딩 정보

- Bluedroid가 링크 키를 NVS에 저장한다. 별도로 "마지막 연결 주소"를 ESPHome preferences에 저장해서 `address` 미지정 + `name` 지정 시 재부팅 후 discovery 없이 바로 연결한다.

## 8. 리스크

| 리스크 | 영향 | 대응 |
|---|---|---|
| 스피커 자동 꺼짐 | 꺼진 뒤 재생 요청 실패 | 상시 전원/자동 꺼짐 없는 스피커 권장, 실패 트리거 노출, `keep_alive: stream` 옵션 |
| WiFi/BT 공존 끊김 | 재생 중 음 끊김, API 지연 | PSRAM 링버퍼 확대. 하드웨어 테스트(12.4 #3)에서 `underruns`로 측정 |
| 메모리 부족 | 부팅 실패, 디코더 할당 실패 | WROVER 필수, BT 할당 SPIRAM 우선 |
| 연결 대기 중 HTTP 스트림 정체 | 2~5초 블록 동안 HA ffmpeg proxy 타임아웃 가능성 | 하드웨어 테스트(12.4 #2)에서 확인. 문제 시 링버퍼를 연결 대기 시간만큼 확장 (44.1k stereo 약 176KB/s) |
| mixer 강제 정지 | mixer 구성에서 연결부터 하면 짧은 TTS가 잘림 | 권장 구성을 파이프라인 직접 연결로 변경, mixer 구성은 `keep_alive: link` (6절) |
| 스피커가 스트림 시작 거부 | 재생이 끝나지 않음 | 3회 실패 또는 마감 시간 초과 시 포기 + 연결 해제 (12.5 M3) |
| 스피커 호환성 | 일부 모델 SSP/코덱 협상 실패 | 여러 모델로 테스트, 로그 상세화 |
| 연결음/앰프 기상 | 첫 음절 묻힘 | `preroll` |

## 9. 진행 단계

| 단계 | 내용 | 완료 기준 | 상태 |
|---|---|---|---|
| 1. PoC | 하드코딩 MAC으로 연결, 사인파 재생, WiFi 동시 부하 | 10분 이상 끊김 없이 재생, 메모리 여유 확인 | 건너뜀. 2단계 코드 + `log_stats_interval`로 하드웨어 테스트에서 함께 확인 |
| 2. speaker 플랫폼 | `a2dp_speaker` + 공식 media_player. 재생 시 연결, idle 해제, keep_alive, 연결 실패 처리, timeout, connect/disconnect 액션 | HA TTS가 잘림 없이 재생, 음악 재생, 연결 실패 시 플레이어가 정상 복귀 | **코드 완료, 머지됨(#388). 하드웨어 검증 대기** |
| 정식 전환 | 하드웨어 검증과 그 결과 반영 (9.1) | 9.1 체크리스트 전부 완료 | 대기 (보드 필요) |
| 3. 연결 관리 | HA 검색/등록(6.1), `address` 선택 항목화 + preferences 저장, 등록 해제(forget), 관련 엔티티/액션 | HA 대시보드에서 YAML 수정 없이 스피커 등록, 재부팅 후 등록 유지 | 미착수 |
| 4. 선택 기능 | AVRCP absolute volume, 스피커 버튼 이벤트 | HA 볼륨과 스피커 볼륨 연동, 버튼 이벤트로 자동화 실행 | 미착수 |

- 정식 전환에는 2단계까지만 있으면 된다. 3·4단계는 편의 기능이라 정식 전환 뒤 각각 별도 PR로 추가해도 된다.
  다만 3단계 전에는 사용자가 스피커 MAC 주소를 직접 알아내서 YAML에 적어야 한다.
- 각 단계는 레포의 단계별 PR 방식(구현 → 독립 리뷰, must-fix 0까지 반복 → PR → squash merge)을 따른다.

### 9.1 정식 전환 체크리스트

experimental 표시를 지우려면 아래를 모두 끝낸다. 끝난 항목은 `[x]`로 바꾸고 결과를 12절에 기록한다.

**하드웨어 검증**

- [ ] PSRAM 있는 기본 ESP32 보드 + 블루투스 스피커로 `examples/poc.yaml` 설치, BT 초기화 에러 없음
- [ ] 12.4 시나리오 1~9 통과
- [ ] 확인 필요 위험 3가지 결론:
  - [ ] 연결 대기(2~5초) 동안 HA ffmpeg 프록시 HTTP 스트림이 끊기지 않음
  - [ ] Wi-Fi/BT 공존 상태에서 10분 이상 재생해도 `underruns` 거의 0
  - [ ] 내부 RAM 여유 충분 (`heap_internal`, 최대 블록). 부족하면 `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`, AVRCP 끄기 검토
- [ ] mixer 구성(`keep_alive: link`)에서도 TTS 잘림 없음
- [ ] (선택) PSRAM 없는 보드에서 12.7 설정으로 부팅/재생 가능 여부 확인. 안 되면 README에 "PSRAM 필수"로 되돌리고 검증 에러로 복원

**결과 반영**

- [ ] 검증 중 나온 문제 수정 (수정 시 독립 리뷰 must-fix 0)
- [ ] 기본값 확정: `preroll`, `timeout`, `idle_disconnect`, `connect_timeout`, `keep_alive`
- [ ] 스피커 자동 꺼짐 시간(12.4 #7) 결과에 따라 README의 스피커 선택 안내 보강

**문서와 공개**

- [ ] README: experimental 표시 삭제, 검증한 보드와 스피커 모델 기재
- [ ] `components/README.md` 컴포넌트 표에 추가
- [ ] 필요하면 `packages/`에 기기 패키지 추가 (`device_base.yaml`의 `power_save_mode: none` 주의)
- [ ] 이 DESIGN.md 삭제. 남겨야 할 내용(제약, 연결 동작)은 README로 옮긴다
- [ ] 메모리(`a2dp-speaker-status`) 갱신 또는 삭제

## 10. 미결 사항

| 항목 | 상태 |
|---|---|
| 사용할 스피커 모델과 자동 꺼짐 동작 (연결 없는 대기 시간) | 미정. 하드웨어 테스트(12.4 #7)에서 기록 |
| 사용할 ESP32 보드 | 미정. 후보: M5Stack Fire, TTGO T-Watch, ESP32-WROVER (PSRAM 권장, 없으면 경고) |
| media/announcement 두 파이프라인을 `mixer`로 합칠지 | **결정됨**: 파이프라인 하나 직접 연결이 권장, mixer는 `keep_alive: link`와 함께 (6절) |
| `esp32_ble`과 공존(BTDM 듀얼 모드)이 필요한지 | 미정. 지금은 동시 사용 불가로 막아 둠. 필요해지면 메모리 재검토 |
| 검색 후 select 옵션을 HA에 반영하는 방법 | 3단계에서 결정 (6.1 대응 후보 1~3) |

## 11. 대안 (참고)

- **squeezelite-esp32**: ESP32-WROVER 펌웨어로 BT 스피커 출력을 이미 지원. LMS/Music Assistant로 HA 연동. ESPHome 통합은 불가.
- **I2S DAC + AUX**: 스피커에 AUX 입력이 있으면 BT 문제(꺼짐, 연결 지연)가 모두 사라짐. ESPHome 공식 기능만으로 가능, S3도 사용 가능.

## 12. 작업 현황 및 인계

> 이 절만 읽어도 이어서 작업할 수 있게 유지한다. 작업할 때마다 갱신한다.

### 12.1 현재 상태 (2026-12-17)

| 항목 | 상태 |
|---|---|
| 1단계 PoC (사인파) | 건너뜀. 2단계 코드에 `log_stats_interval` 통계 로그를 넣어서, 실제 미디어 플레이어로 바로 PoC를 한다. |
| 2단계 speaker 플랫폼 | **코드 완료, 컴파일 확인, 코드 리뷰 통과(must-fix 0), 하드웨어 미검증** |
| 정식 전환 (9.1) | 대기. 보드가 생기면 하드웨어 검증부터 |
| 3단계 연결 관리 (HA 검색/등록 등) | 미착수 |
| 4단계 AVRCP | 미착수 |
| 커밋/PR | 2단계 [#388](https://github.com/eigger/espcomponents/pull/388) squash merge (c2f1811). experimental 상태라 컴포넌트 목록에는 없음 |

구현된 것:

- `speaker: platform: a2dp_speaker` (기본 ESP32 전용), 공식 speaker 미디어 플레이어 + `mixer` 뒤에서 동작
- 재생 시 연결(`keep_alive: none`), `link`/`stream` 상시 연결, `keep_alive_dither`
- 데이터 없음 `timeout`(기본 2s, mixer 뒤에서 재생 종료 판단), 스트림 시작 거부 3회 / 마감 시간 초과 시 포기 + 연결 해제
- 연결 대기 중 버퍼링(백프레셔), `preroll` 무음, `idle_disconnect`, `connect_timeout`, `reconnect_interval`
- 연결 실패 / 재생 중 연결 끊김 시 오디오 폐기 → 미디어 플레이어가 멈추지 않고 끝남
- 등록하지 않은 기기의 연결 거부, SSP Just Works + 레거시 PIN 0000 자동 응답
- 소프트웨어 볼륨/뮤트, `on_connected` / `on_disconnected` / `on_connect_failed`
- 액션 `a2dp_speaker.connect` / `disconnect`, 조건 `a2dp_speaker.is_connected`
- C++: `connect()`, `disconnect()`, `is_connected()`, `get_link_state()`, `link_state_to_string()`
- 설정 검증: ESP32 외 칩, BLE 컴포넌트와 동시 사용, Wi-Fi `power_save_mode: none`, 44.1k/2ch/16bit 외 포맷, mixer 뒤 `timeout: never`, `timeout` < 100ms를 거부
- 권장 구성: announcement_pipeline 하나를 a2dp_speaker에 직접 연결. mixer 구성은 `keep_alive: link` 필요 (mixer가 5초 뒤 출력을 강제 정지하므로)

### 12.2 파일

| 파일 | 내용 |
|---|---|
| `a2dp_speaker.h/.cpp` | 컴포넌트 본체. BT 초기화, 링크 상태 머신(`update_link_()`), BT 이벤트 처리(`handle_bt_event_()`), data callback(`fill_audio_()`) |
| `speaker.py` | 스키마, 검증, sdkconfig, 액션/조건 등록 |
| `README.md` | 사용자 문서 (옵션 표가 기준) |
| `examples/poc.yaml` | 하드웨어 PoC용 전체 기기 설정 (HA 버튼/센서 포함) |
| `../../tests/components/a2dp_speaker/test.esp32-idf.yaml` | CI 컴파일 테스트 |

### 12.3 빌드 / 검증 방법

- 기준 버전: **ESPHome 2026.12.1 (ESP-IDF 6.1.1)**. CI는 최신 `pip install esphome`을 쓴다.
- Windows에서는 **PowerShell**에서 빌드한다. Git Bash(MSYS)에서는 ESP-IDF 6 설치 단계가 `MSys/Mingw is not supported`로 실패한다.

```powershell
esphome config tests\components\a2dp_speaker\test.esp32-idf.yaml
esphome compile tests\components\a2dp_speaker\test.esp32-idf.yaml
```

검증 완료 (2026-12-17):

- 테스트 설정(mixer 구성) 컴파일 성공: RAM 68.8% (85,756 / 124,580 B 정적), Flash 76.0%
- 최종 sdkconfig에 BT/Classic/A2DP/BR_EDR_ONLY/SW coexist/SPIRAM 할당이 들어간 것 확인
- `examples/poc.yaml` 설정 검증 통과 (로컬 소스로 바꿔서)
- 거부되어야 하는 설정 6종(S3 보드, `power_save_mode: none`, `esp32_ble_tracker` 동시 사용, `sample_rate: 48000`, mixer 뒤 `timeout: never`, `timeout: 50ms`) 모두 의도한 메시지로 거부됨
- 독립 코드 리뷰 3회, 최종 must-fix 0건 (12.5)
- 권장 구성(`examples/poc.yaml`, announcement_pipeline 직접 연결)도 컴파일 성공: RAM 68.9%, Flash 76.6%

### 12.4 하드웨어 테스트 절차 (다음 할 일)

준비물: PSRAM 있는 기본 ESP32 보드(M5Stack Fire, TTGO T-Watch, ESP32-WROVER 등), 블루투스 스피커, 스피커 MAC 주소.

1. `examples/poc.yaml`의 `board`, `speaker_address`를 채우고 설치한다. (컴포넌트가 master에 머지되기 전이면 `external_components`를 로컬 경로로 바꾼다.)
2. 로그에서 BT 초기화 에러가 없는지, `Stats:` 로그의 `heap_internal` 여유를 확인한다.
3. 스피커를 페어링 모드로 두고 HA에서 "BT Connect" → `Paired with ...`, `Connected` 로그 확인.
4. 아래 시나리오를 확인한다.

| # | 시나리오 | 통과 기준 |
|---|---|---|
| 1 | 연결된 상태에서 HA TTS | 첫 음절이 잘리지 않음, `underruns` 증가 없음 |
| 2 | 연결 끊긴 상태에서 HA TTS (on-demand) | 2~5초 뒤 처음부터 끝까지 재생, 미디어 플레이어가 idle로 돌아옴 |
| 3 | 음악 10분 이상 재생 (Wi-Fi 부하) | 끊김 없음, `underruns` 거의 0, heap 감소 없음 |
| 4 | 재생 끝나고 `idle_disconnect` 경과 | `Idle, disconnecting` 로그, 스피커가 휴대폰과 연결 가능 |
| 5 | 스피커 전원을 끈 상태에서 TTS | `connect_timeout` 뒤 `on_connect_failed`, 미디어 플레이어가 멈추지 않고 idle로 돌아옴 |
| 6 | 재생 중 스피커 전원 끄기 | 미디어 플레이어가 멈추지 않고 끝남, 이후 다시 켜고 재생 가능 |
| 7 | 연결 없이 스피커 방치 | 몇 분 뒤 꺼지는지 기록 (keep_alive 기본값 결정용) |
| 8 | `keep_alive: stream` | TTS 즉시 재생, 스피커가 꺼지지 않는지 (꺼지면 `keep_alive_dither: true`) |
| 9 | 볼륨/뮤트 조절 | 볼륨 단계가 자연스러움, 뮤트 동작 |

결과는 이 절(12.1, 12.6)에 기록한다.

### 12.5 코드 리뷰 기록

리뷰는 독립 리뷰어(Opus)가 ESPHome 2026.12.1 / ESP-IDF 6.1.1 소스와 대조해서 한다. must-fix가 0이 될 때까지 반복한다.

**1차 (2026-12-17)** — must-fix 4건, 제안 7건. 모두 반영:

| # | 문제 | 반영 |
|---|---|---|
| M1 | `timeout: 0ms`면 시작하자마자 정지해서 재생 불가 | 최소 100ms, 이번 재생에서 오디오가 한 번이라도 들어온 뒤에만 timeout 계산 (`wrote_since_start_`) |
| M2 | `next_start_at_ = 0` → 가동 24.8일 이후 스트림 시작 안 됨 (millis 부호 비교) | `millis()`로 설정 |
| M3 | 스피커가 스트림 시작을 계속 거부하면 재생이 영원히 안 끝남 (IDF에서 ack 못 받은 명령은 BUSY로 남음) | `start_failed_()` 3회 → `stream_failed_()`: 폐기 + `on_connect_failed` + 연결 해제. 재생 시작 후 `connect_timeout + 10s` 안에 STREAMING이 안 되면 같은 처리 |
| M4 | mixer 뒤에서 처음 연결할 때 짧은 TTS가 잘림: mixer 소스가 5초 뒤 출력 speaker를 강제 `stop()` | 권장 구성을 **announcement_pipeline 하나를 a2dp_speaker에 직접 연결**로 변경 (타임아웃 없이 기다림). mixer 구성은 `keep_alive: link` 필수로 문서화 |
| S5 | 500ms timeout이면 네트워크가 잠깐 멈출 때 곡 중간에 스트림이 끊김 | 기본 `2s` |
| S6 | `stop()` 후 늦게 들어온 오디오가 다음 재생 앞에 섞임 | STARTING→RUNNING 시점에 버퍼 reset |
| S7 | STARTING 중 `finish()`가 사라짐 | `finishing_`은 `start()`에서 초기화 |
| S8 | 폐기 모드에서 mixer 소스가 5초 기다림 | 폐기한 프레임도 `audio_output_callback_`으로 보고 |
| S9 | PSRAM 없으면 런타임에 실패 | 설정 검증에서 `psram:` 필수 → 이후 사용자 요청으로 경고로 완화, 버퍼 기본값 축소 (12.7) |
| S10 | mixer 뒤에서 `timeout: never`면 스트림이 안 멈춤 | 설정 검증에서 거부 |
| S11 | 연결 타임아웃 후에도 페이징이 계속됨 | 시도했으나 2차 리뷰에서 무효로 확인 (아래) |

**2차 (2026-12-17)** — must-fix 1건, 제안 3건. 모두 반영:

| # | 문제 | 반영 |
|---|---|---|
| M1 | 재생 마감 시간이 재생 시작 기준이라, 곡 중간에 스피커가 일시정지(AVDTP suspend)하면 바로 실패 처리됨 | STREAMING에서 벗어날 때마다 마감 기준(`playback_started_at_`)을 다시 잡음 |
| S2 | 연결 중(OPENING) `esp_a2d_source_disconnect()`는 Bluedroid가 무시함 → S11 수정은 효과 없음 | 호출 제거, 주석으로 이유 기록 (Bluedroid가 스스로 포기할 때까지 기다림) |
| S3 | `keep_alive: stream`에서 스피커가 계속 거부하면 재연결/실패 루프 + `on_connect_failed` 반복 | 실패 보고는 실제 스트리밍이 되거나 새 재생이 시작될 때만 다시 허용. 재생 중이 아닐 때 실패하면 재연결 간격 4배 |
| S4 | timeout 정지 직후 들어온 작은 조각이 다음 재생 시작 시 버려짐 | 2s 기본값에서는 무해. 주석으로 기록 |

**3차 (2026-12-17)** — **must-fix 0건.** 제안 2건 반영: DISCONNECTED 처리에서 재연결 시각을 늦추기만 하도록(4배 back-off 유지), README에 `on_connect_failed`가 장애당 한 번이라는 의미 명시.

**4차 (2026-12-17, 외부 정적 리뷰)** — 4건 모두 반영:

| # | 문제 | 반영 |
|---|---|---|
| H1 | 재생 중 `disconnect()` 후 자동 재연결 | 재생을 폐기 모드로 전환 (`discard_playback_()`); 연결 중 `disconnect()` 뒤 늦은 CONNECTED도 다시 끊음 |
| H2 | 연결/스트림 실패 시 버퍼에 남은 프레임이 mixer에 정산 안 됨 | `discard_playback_()`가 남은 프레임을 `audio_output_callback_`으로 보고한 뒤 버퍼 비움 (실패·링크 끊김·수동 disconnect 공통) |
| M3 | `disconnect()` → `connect()` 후 `keep_alive: stream` 미복구 | `connect()`에서 `user_disconnected_` 초기화 |
| M4 | 설정하지 않은 기기의 PIN/SSP 페어링 승인 | `is_peer_()`로 설정한 MAC만 승인 |

**5차 (2026-12-17, 외부 정적 리뷰)** — 4건 반영:

| # | 문제 | 반영 |
|---|---|---|
| H1 | 재생 중 연결 도중 `disconnect()` 후 늦은 CONNECTED가 유지됨 (`STATE_STOPPED` 조건) | 조건 제거, `on_connected` 호출 전에 다시 끊음 |
| H2 | `discard_playback_()`의 available/reset 경쟁으로 프레임 이중 정산 | 실제로 읽어낸 바이트만 정산, `streaming_=false`를 먼저, 루프에서 늦게 쓰인 잔여분 재정산 |
| M1 | 폐기 상태에서 `connect()`가 막힘 | 명시적 `connect()`(`user_wants_link_`)는 폐기 중에도 링크 연결 허용 (재생 복구는 안 함) |
| M2 | start() 직후 disconnect()가 loop의 초기화에 덮임 | `disconnect_pending_`로 순서 보존 |

**6차 (2026-12-17, 외부 정적 리뷰)** — 3건 반영, 1건 보류:

| # | 문제 | 반영 |
|---|---|---|
| H1 | `end_playback_()`가 `discard_`를 풀어 늦게 쓰인 잔여 오디오가 남음 | 잔여분 정산을 종료 판단보다 먼저, `end_playback_()`에서도 해제 전에 정산 |
| M1 | `disconnect_pending_`이 취소된 시작 요청과 함께 초기화되지 않음 | `stop()`에서 초기화 |
| M2 | DISCONNECTED의 재연결 대기가 즉시 `connect()`/새 재생을 덮어씀 | `immediate_connect_` 플래그로 명시적 요청에는 대기 미적용 |
| L1 | 큰 버퍼 폐기 시 루프 부하 | 보류: 측정 후 `receive_acquire()/release()` 검토 |

**7차 (2026-12-17, 외부 리뷰 — 모의 구현으로 상태 머신 시나리오 실행)** — 3건 반영:

| # | 문제 | 반영 |
|---|---|---|
| M1 | 이미 연결된 상태에서 시작한 재생이 `immediate_connect_`를 남겨 이후 재연결 간격이 무시됨 | 연결돼 있지 않을 때만 설정 |
| M2 | `stream_failed_()`에서 `on_connect_failed` 안의 `connect()`가 이후 back-off에 덮임 | 상태·back-off 확정 후 마지막에 콜백 호출 |
| M3 | start → disconnect → connect 순서에서 `user_disconnected_`가 다시 true로 돌아감 | `!user_wants_link_`로 사용자의 마지막 의사 유지 |

추가로 리뷰 전에 직접 찾아 고친 것: mixer가 출력 speaker의 `finish()`를 부르지 않아서 링크가 영원히 스트리밍하던 문제 → `timeout` 옵션 추가 (I2S speaker와 같은 방식).

### 12.7 PSRAM 없는 구성 (빌드 추정, 하드웨어 미검증)

사용자 요청으로 PSRAM을 필수에서 경고로 바꿨다. 근거를 남기기 위해 PSRAM 없는 `examples/poc.yaml`
(보드 `esp32dev`, `psram:` 제거, 미디어 플레이어 `buffer_size: 32000`, a2dp `buffer_duration` 기본 200ms)을 빌드했다.

**빌드 결과 (ESPHome 2026.12.1, IDF 6.1.1)**: 성공. 정적 DRAM 85,475 / 124,580 B (68.6%), IRAM 105,183 / 131,072 B (80.3%),
Flash 74.1%. 정적 DRAM 상위: `libbt` 32 KB, `libsrc`(ESPHome) 11.5 KB, `libnet80211` 10.9 KB.
관련 sdkconfig: Wi-Fi static RX 16, dynamic RX/TX 64/64, BR/EDR ACL 2.

**실행 중 내부 힙 추정** (정적 사용량 외에 런타임에 잡히는 것. 수치는 일반적인 범위의 추정치):

| 항목 | 추정 |
|---|---|
| 부팅 직후 내부 힙 (DRAM ~320 KB − BT 컨트롤러 예약 ~56 KB − 정적 85 KB) | **약 180 KB** |
| Wi-Fi 드라이버 + static RX 16×1.6 KB | 40~50 KB (스트리밍 중 dynamic 버퍼로 +10~30 KB) |
| 시스템 태스크, lwIP, API, mDNS | 20~30 KB |
| Bluedroid + A2DP (태스크 스택, L2CAP/SBC, 컨트롤러 동적 할당) | 50~70 KB |
| 오디오: a2dp 링버퍼 35 KB + 미디어 버퍼 32 KB + 파이프라인 태스크 스택 ~15 KB | 약 82 KB |
| 디코더: WAV / FLAC | 0 / 20~40 KB |
| **합계 (WAV)** | **약 190~260 KB** |

**결론**: WAV로 써도 0~80 KB 정도 모자랄 가능성이 높다. 낮은 쪽 추정이 맞으면 겨우 들어가지만 여유가 없어서,
Wi-Fi dynamic 버퍼가 늘거나 힙이 조각나면 할당 실패가 난다. 그래서 "허용하되 미검증"으로 두고 README에
최소 구성을 안내했다. 시도한다면 추가로 줄일 수 있는 것:

- a2dp `buffer_duration: 100ms`, 미디어 플레이어 `buffer_size: 16000`, `format: WAV`
- Wi-Fi static RX 버퍼 수 축소 (`CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM`), `web_server` 등 큰 컴포넌트 제거
- AVRCP를 쓰지 않으므로 끄는 옵션 검토 (현재는 IDF 기본)

정확한 답은 PSRAM 없는 DevKit 한 장으로 나온다. 스피커 없이 부팅만 해도 BT/Wi-Fi 초기화 뒤
`log_stats_interval`의 `heap_internal`(최대 블록)을 보면 된다. 재생 시 오디오 82 KB 이상이 더 필요하다.

### 12.6 남은 일 / 알려진 문제

다음 할 일 순서: **9.1 정식 전환 체크리스트** → 3단계 → 4단계.

- 하드웨어 미검증. 특히 확인 필요: 연결 대기(2~5초) 동안 HA ffmpeg 프록시 HTTP 스트림이 끊기지 않는지, Wi-Fi/BT 공존 시 끊김, 내부 RAM 여유.
- 3단계: HA에서 스피커 검색/등록(6.1), `address` 선택 항목화와 preferences 저장, 등록 해제.
- 4단계: AVRCP absolute volume, 스피커 버튼 이벤트.
- 이후 ESP-IDF에서 legacy A2DP data callback이 제거되면 external codec API로 이전 (7.2 참고).
- 컴포넌트 루트 `README.md`의 컴포넌트 표에 아직 추가하지 않았다 (9.1 정식 전환 때 추가).
