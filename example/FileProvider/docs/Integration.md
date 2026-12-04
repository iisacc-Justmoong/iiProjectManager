# iiFileProvider 패키지 통합

## 제공 범위

`ProviderPackage`는 iiProjectManager의 `PackagePort`를 구현하는 독립 조합 계층이다. 프로젝트 경로 자체를 절대 `.iiproject` 디렉터리로 받아 manifest와 정규 메타데이터를 iiFileProvider Native의 `File`로 읽고 쓰며 `TemporaryDirectory`, `publishDirectoryExclusive`, `File::update`와 `TemporaryLease`를 이용해 생성과 게시를 수행한다. 메타데이터 SHA-256과 UTC 시각도 provider가 공급한다. 경로 상태와 존재 확인에는 C++ 표준 filesystem을 사용한다. 이는 앱이나 에이전트가 프로젝트 패키지를 iiFileProvider로 다루는 구현이며 core SDK의 다른 SDK에 대한 직접 의존성은 없다.

이 통합은 일반 디렉터리 패키지를 관리한다. iiFileProvider `Catalog`에 디렉터리 패키지를 단일 파일로 등록하거나 OS에 확장자·아이콘·패키지 표시를 등록하지 않는다. 설치된 Catalog의 `registerFile`은 일반 파일에 관한 계약이다. Finder에서 디렉터리를 단일 문서처럼 표시하는 일은 향후 해당 앱의 타입 등록과 플랫폼 검증이 필요하다.

최초 생성은 같은 부모 디렉터리의 임시 경로에서 준비하고 목적지가 없을 때만 단독 게시한다. 수정은 `.iiproject-control` 잠금을 사용하는 협력 작성자끼리 기존 manifest 원문을 비교하고, 불변 revision을 게시한 뒤 manifest를 교체한다. 잠금은 기다리지 않고 충돌을 반환한다. 같은 immutable revision이 이미 존재하면 바이트를 비교하여 재시도할 수 있다. 목적지 중복은 충돌 오류이며, 그 밖의 게시 실패는 I/O 오류로 반환한다. 플랫폼 또는 파일 시스템이 단독 디렉터리 게시를 지원하지 않으면 생성은 실패한다.

에셋 가져오기는 provider `Device`와 `AtomicSave`를 사용해 최대 1 MiB 버퍼로 복사한다. 진행량과 취소 토큰을 받을 수 있으며 목적지의 기존 파일은 대체하지 않는다. 소스의 크기와 수정 시각을 전후 비교하지만 모든 동시 편집을 탐지하는 강한 스냅샷 보장은 아니다. 내용 해시는 자동 계산하지 않는다. 복사 후 명시적 의미 등록이 실패하면 미등록 에셋이 남을 수 있다. 대용량 외부 모델은 복사 대신 외부 참조로 둘 수 있다.

패키지 내부 심볼릭 링크와 경로 탈출을 거부한다. 상태 확인과 파일 열기 사이에 악의적인 프로세스가 경로를 교체하는 경쟁 조건을 막는 완전한 보안 샌드박스는 아니다. 외부의 절대 로컬 경로는 존재 여부를 확인하고, `society:`나 URL 같은 다른 식별자는 자동 다운로드 없이 `unresolved`를 반환한다. 외부 참조의 수명·인증·복구와 콘텐츠 해시 확인은 호스트 책임이다.

## 빌드와 API

별도 프로젝트로 구성해야 한다. core를 먼저 `resources/dependencies/fileprovider-example`에 임시 설치하고 그 경로와 iiFileProvider·iiJson·iiSDKCore의 설치 경로를 소비자 CMake prefix에 전달한다. 컴파일 산출물은 `build/`에 두며 사용자의 실제 설치 경로를 수정하지 않는다.

```sh
cmake -S . -B build -DIIPROJECTMANAGER_WITH_SQLITE=ON -DBUILD_TESTING=ON
cmake --build build
cmake --install build --prefix "$PWD/resources/dependencies/fileprovider-example"
cmake -S example/FileProvider -B build/fileprovider \
  -DCMAKE_PREFIX_PATH="$PWD/resources/dependencies/fileprovider-example;$HOME/.local/SDK/iiFileProvider;$HOME/.local/SDK/iiJson;$HOME/.local/SDK/iiSDKCore"
cmake --build build/fileprovider
ctest --test-dir build/fileprovider --output-on-failure
```

설치 후 `find_package(iiProjectManagerFileProvider CONFIG REQUIRED)`와 `iiProjectManagerFileProvider::Provider`를 사용한다. 이 브리지는 core의 SQLite 옵션과 iiFileProvider Native·Temporary가 필요하며, 명령행은 JSON 출력에 iiJson을 사용한다. macOS와 Unix의 설치 명령행에는 공통 설치 접두의 라이브러리 경로와 빌드 시 사용한 외부 공유 라이브러리 경로가 기록된다. 다른 위치로 제공자를 옮기면 실행 환경이나 재빌드가 필요할 수 있다. 최종 애플리케이션이 두 SDK를 조합하고 사용자 인증·권한을 공급해야 한다.

## 에이전트 JSON 명령

`ii-project COMMAND /absolute/Example.iiproject --option value`는 성공 시 JSON 객체를 stdout에 출력하고 종료 코드 0을 반환한다. 실패는 `ok: false`와 오류 내용을 출력하고 0이 아닌 코드를 반환한다. 각 호출은 열려 있는 revision을 사용하며, 다음 페이지를 조회할 때 같은 revision인지 호출자가 확인해야 한다.

```sh
ii-project create /absolute/Character.iiproject --actor urn:user:artist \
  --id urn:project:character --name Character --goal-id urn:goal:ready \
  --goal 'Complete a commercial 3D character' --requirement 'Reusable rig' \
  --completion 'Ready for publication'
ii-project inspect /absolute/Character.iiproject
ii-project query /absolute/Character.iiproject --kind resource --text model --limit 50
ii-project describe /absolute/Character.iiproject --id urn:resource:model
ii-project relations /absolute/Character.iiproject --node urn:entity:character --include-proposals true
ii-project traverse /absolute/Character.iiproject --id urn:entity:character --depth 4
ii-project resolve /absolute/Character.iiproject --id urn:resource:model
ii-project validate /absolute/Character.iiproject --availability true
ii-project history /absolute/Character.iiproject --limit 50
```

변경 명령은 명시적인 `--actor`가 필요하다. `set-goal`, `add-entity`, `add-resource`, `relate`, `confirm`, `import`, `rebuild-index`를 지원한다. `add-resource`는 `--id`, `--name`, `--purpose`, `--location embedded|reference`, `--locator`가 필수이며 `--derived true`, `--sha256`, `--size`는 선택이다. `import`는 `--source` 절대 경로와 `--destination assets/...`를 받아 파일만 복사하며 별도로 `add-resource`를 호출해야 한다. `relate`에 `--role agent`를 주면 관계는 추론 제안으로 저장된다. `confirm`은 사용자 역할의 명시적 확인이다. `extensions`는 검색에 포함되지 않은 알 수 없는 JSON-LD 노드와 컨텍스트를 보여 준다. 스키마 전체 편집과 관찰 관계의 작성은 C++ 트랜잭션 API에서 제공한다.

CLI의 `--actor`와 `--role`은 로컬 호출자의 선언이지 인증된 신원이 아니다. 신뢰하지 않는 에이전트에 CLI를 직접 노출하지 말고 인증과 권한을 검증하는 호스트를 사이에 둬야 한다. 위 경로는 명령 구문 예시이며 존재하는 사용자 프로젝트를 만들거나 수정하지 않는다.
