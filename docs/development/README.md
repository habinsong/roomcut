# Roomcut 개발 문서

기준: 2026-09-10. 기존 감상 중심 UI/UX, 탭 구성, 유리 효과와 디자인 토큰을 유지합니다.
목표는 지속 개발이며, 테스트 통과나 이번 작업의 완료를 전체 제품의 완성으로 취급하지 않습니다.

진단 실행은 `open -n build/Roomcut.app --args --attach-engine`이며 이미 실행 중인 엔진에 실제 UI를 연결합니다.
이 모드는 서비스를 시작하거나 종료하지 않으며 UI 조작은 실제 엔진에 반영됩니다. 검사 전 설정을 보존하고 복구를 확인합니다.

## 문서 안내

| 문서 | 내용 |
|---|---|
| [이어가기](continuation.md) | 컨텍스트 압축 뒤 읽을 현재 작업·실행 핸들·미완료 변경과 다음 단계 |
| [전체 구현 목록](generated/README.md) | 폴더별 모든 대상 파일, 바이트 수, 행 수, SHA-256, 생략 없는 텍스트 원문 |
| [기계 판독 목록](generated/manifest.json) | 원본 경로와 원문 보관 경로를 1:1로 연결하는 전체 목록 |
| [책임 구조](architecture/current.md) | 현재 구현 경계, 큰 파일의 책임 집중, 분리 순서와 검증 조건 |
| [개발 계획](plan/roadmap.md) | 안정화 → 책임 분리 → EQ 개선 → 측정과 최적화의 실행 단위 |
| [현재 이슈](issues/current.md) | 재현된 결함, 검증 완료 범위, 미검증 항목과 다음 행동 |
| [웹 레퍼런스](references/catalog.md) | 직접 확인한 공식 자료, 확인일, 적용할 코드와 한계 |
| [스피커 Wide·Space 처리 비용](verification/2026-12-25-space-cost.md) | 1.1.4 대비 CPU, 최적화 전후 출력 차이 |
| [첫 재생 음량·변경 코드 점검](verification/2026-12-25-first-play-review.md) | 처음 듣는 곡의 음량 오차, 점검에서 찾은 결함과 수정 |
| [앨범 음량 유지·선형 위상 EQ 지연](verification/2026-12-25-album-latency.md) | 지연 전후, 응답 오차, 이어 재생한 곡의 음량과 미확인 |
| [스피커 거리·선형 위상 EQ·곡별 음량 맞춤](verification/2026-12-24-distance-phase-track.md) | 지연, 응답 오차, 음량 오차, 비용과 미확인 |
| [최적화·트루피크 리미터·작은 음량 보정](verification/2026-12-24-limiter-loudness.md) | 비용 전후, 왜곡·트루피크, 등청감 맞춤 오차와 미확인 |
| [Space 엔진 교체와 Auto](verification/2026-12-24-space.md) | 스피커 3D·Auto·출력 자동 전환·프리셋 재측정의 수치와 미확인 |
| [전수 점검과 수정](verification/2026-12-23-audit.md) | 2026-12-23 결함·수정·검사 결과, 확인하지 못한 것과 남긴 한계 |
| [기능 다섯 가지](verification/2026-12-23-features.md) | EQ 파일 가져오기, 단축키·URL, 새 버전 확인, 통화 중 끄기, 앱별 음량의 동작·검사·미확인 |
| [1.1.4 릴리스 노트](../RELEASE_NOTES_1.1.4.md) | 영어·한국어·일본어·프랑스어·독일어 사용자 변경 사항 |
| [1.1.4 빌드·패키지 확인](verification/2026-12-23-release-1.1.4.md) | 버전·서명·검사와 `.pkg`/`.dmg` 체크섬 |
| [1.1.3 릴리스 노트](../RELEASE_NOTES_1.1.3.md) | 영어·한국어·일본어·프랑스어·독일어 사용자 변경 사항 |
| [1.1.3 빌드·패키지 확인](verification/2026-12-23-release.md) | 버전·서명·검사와 `.pkg`/`.dmg` 체크섬, 1.1.2에서 달라진 것 |
| [1.1.2 릴리스 노트](../RELEASE_NOTES_1.1.2.md) | 영어·한국어·일본어·프랑스어·독일어 사용자 변경 사항 |
| [1.1.2 빌드·패키지 확인](verification/2026-10-06-release.md) | 버전·서명·검사와 `.pkg`/`.dmg` 체크섬, macOS 26.5 SDK 확인, 1.1.1에서 달라진 것 |
| [1.1.1 빌드·패키지 확인](verification/2026-09-17-release.md) | 이전 릴리스의 로컬 확인 범위 |
| [최근 실제 앱/사운드 검사](verification/2026-09-08-sound-check.md) | 설치 엔진/iFi 실제 경로의 재생·처리/우회·복구·한계 |
| [바이패스 소유권 검사](verification/2026-09-08-bypass-ownership.md) | 직접 선택과 측정 복구의 경합·쓰기 순서·평가용 요청 추적 |
| [앱 경계 분리](verification/2026-09-10-app-boundaries.md) | 폴링 판단과 Now Playing 프레이밍·시간·가사 수명의 분리와 검사 |
| [지연 보고와 재개방 순서](verification/2026-09-10-latency-and-routing.md) | 엔진이 더하는 지연의 측정 대조와 출력 재개방 순서 검사 |
| [선택적 다이내믹 EQ](verification/2026-09-10-dynamic-eq.md) | 밴드별 다이내믹 동작의 설계·검사·비용과 전달 경로 |
| [DSP 비용 재측정](verification/2026-09-10-dsp-cost.md) | 체인·비교·리샘플러의 블록 주기 대비 여유와 렌더 할당 |
| [엔진 경계 분리](verification/2026-09-10-engine-boundaries.md) | 진단·서비스 수명·드라이버 급전 감시의 분리와 새 네이티브 검사 |
| [Room Tune 회차 중단·기한](verification/2026-09-09-roomtune-round.md) | 캡처/재생 중단, 기한 뒤 완료, 느린 정지와 녹음 소실의 검사 범위 |
| [Room Tune 수명 검사](verification/2026-09-08-roomtune-lifecycle.md) | 권한·취소·우회 복구·회차 정리와 평가용 UI |
| [Room Tune 입력 검증](verification/2026-09-08-roomtune-input.md) | PCM 변환·WAV 형식·클록/잡음 입력 행렬 |
| [클라이언트 책임 분리](verification/2026-09-08-client-boundary.md) | C 변환/Mach와 HAL 장치 접근의 책임 분리·동작 비교 |
| [장치 명령 반환값](verification/2026-09-08-device-control-results.md) | 기본 출력의 성공 처리·형식 변경 실패·안전한 밸런스 쓰기 |
| [C 볼륨 검증](verification/2026-09-08-client-volume.md) | C 볼륨 쓰기의 단계별 실패 전파·부분 적용·호환 경로 |
| [미터 폴링 검증](verification/2026-09-08-meter-polling.md) | 느린 장치 읽기와 미터의 독립 처리·대기열 제한·취소 |
| [장치 쓰기 검증](verification/2026-09-08-device-writes.md) | 순서·오류·대기열과 실제 평가용 조작 확인 |
| [앱 폴링 검증](verification/2026-09-08-app-polling.md) | 장치 읽기·늦은 응답·편집 보호와 UI 확인 |
| [명령·응답 검증](verification/2026-09-08-engine-commands.md) | 실제 통신·저장 왕복과 저장 정밀도 |
| [출력 복구 검증](verification/2026-09-08-output-recovery.md) | 재시도 정책·렌더 속도 감시의 재현과 검사 |
| [장치·볼륨 검증](verification/2026-09-08-device-services.md) | 볼륨 결함·콜백 수명과 실제 CoreAudio 등록/해제 |
| [HELLO·시간 초과 검증](verification/2026-09-08-hello.md) | 연결 검증과 권한 정리의 실제 실행 결과와 원시 자료 |
| [문서화·생존 확인 검증](verification/2026-09-08.md) | 최초 문서 체계 구축과 생존 확인 메시지 검사 |
| [이전 진행 기록](../ENGINEERING_PLAN.md) | 문서 분리 이전의 상세 작업 이력; 당시 수치는 현재 결과와 구분 |

## 전체 구현 기록의 범위

Git 추적 파일과 Git이 무시하지 않는 미추적 파일을 현재 디스크 내용으로 기록합니다.
소스, 테스트, 빌드 설정, CI, 스크립트, 스키마, 기존 문서, 로컬 `AGENTS.md`가 대상입니다.
텍스트 파일은 `generated/source/<원래 경로>.txt`에 요약이나 생략 없이 바이트 그대로 보존합니다.
이미지 등 바이너리는 원본 링크·크기·해시로 남깁니다. 구현 원본이 편집의 기준입니다.

빌드 산출물·패키지 캐시·Git 내부 자료는 구현 소스가 아니므로 목록에서 제외합니다.
비밀 파일은 읽거나 복제하지 않습니다. 생성 문서 자신은 재귀 복사를 막기 위해 빼둡니다.
이 범위와 제외 규칙은 생성기와 전체 목록 첫머리에도 명시합니다. 심볼릭 링크는 자동 추적하지 않고 오류로 알립니다.

```bash
python3 scripts/update-development-docs.py
python3 scripts/update-development-docs.py --check
```

새 파일의 추가, 내용 변경, 삭제, 보관 원문의 손상 모두 `--check`가 실패로 감지합니다.
수동 문서나 증거 자료를 갱신한 뒤에도 위 두 명령을 실행합니다. 생성 폴더 안에 수동 문서를 작성하지 않습니다.

## 지속 작업 순서

1. `git status --short`와 현재 이슈를 확인하고 진행 중인 변경을 보존합니다.
2. 가장 높은 우선순위의 독립적인 작업 하나를 고릅니다. 증상이 불분명하면 먼저 재현합니다.
3. 관련 공식 웹 문서를 다시 열고 확인일·적용 범위·출처를 갱신합니다. 열지 못한 자료를 검증된 근거로 쓰지 않습니다.
4. 현재 코드의 책임 경계를 읽고 최소 수정합니다. 새 기능의 기본값은 기존 동작을 유지합니다.
5. 실패 재현 검사 → 수정 후 동일 검사 → 관련 전체 검사 순서로 진행합니다.
6. 실제 결과와 원시 자료를 검증 폴더에 기록하고 이슈·계획·전체 구현 원문을 갱신합니다.
7. 다음 작업 하나를 남깁니다. 하드웨어 동작이나 청취 품질은 관찰하기 전까지 성공으로 적지 않습니다.

현재 작업에 매시간 이어서 실행하는 자동화 `roomcut`을 등록했습니다.
의미 있는 완료·실패·사용자 조치가 있을 때 알리도록 설정했습니다.
로컬 실행에는 컴퓨터가 켜져 있고 앱이 실행 중이어야 하며, 사용 한도와 도구 가용성의 영향을 받습니다.
[OpenAI의 예약 작업 안내](https://learn.chatgpt.com/docs/automations?surface=app)를 2026-09-08 확인했습니다.

커밋·푸시·배포·드라이버 설치·시스템 오디오 변경은 이번 문서화/자동화 설정에서 다루지 않습니다.
