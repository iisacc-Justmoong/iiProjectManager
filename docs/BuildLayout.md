# 빌드와 리소스 경계

모듈과 테스트의 컴파일 결과는 `build/`에 둔다. 기본 CMake 설치 경로와 `install.sh`의 기본 경로는 `~/.local/SDK/iiProjectManager`이며 명시적인 설치 prefix는 그대로 존중한다. SQLite 인덱스는 기존 기본 설정을 유지한다. 테스트에 쓰는 일시적 리소스는 `resources/.t/`에서 격리하고 정상 종료나 예외 후 제거한다. 강제 종료로 정리 코드가 실행되지 않으면 남은 공간의 사용 여부를 확인한 뒤 정리한다.

Society의 기존 빌드가 참조하는 모듈과 FileProvider 브리지 패키지는 `resources/dependencies/society-compat/`에 보존한다. Unix의 최상위 `build/` 구성은 이전 `stage`와 `stage-bridge` 경로를 해당 자료에 연결한다. 다른 파일이나 다른 링크를 덮어쓰지 않는다. Windows에서는 자동 호환 링크를 만들지 않으므로 해당 패키지 경로를 직접 지정한다. 기존 사용자 파일은 필요할 때 `resources/.recovery/`에 보존한다.

테스트 작업 공간 도구는 `IIPROJECTMANAGER_TEST_PROVIDER_PYTHON_DIR`로 Python 어댑터 위치를 지정할 수 있다. 이는 테스트 전용이며 프로젝트 관리 라이브러리 자체는 다른 SDK 모듈을 찾거나 링크하지 않는다. `install.sh`의 `BUILD_JOBS`로 빌드 병렬도를 조절한다.

테스트 인자의 `@WORK@/경로`는 실행 플랫폼의 경로 구분자로 변환한다. 기본 설치 경로 검사는 Windows의 역슬래시와 CMake의 슬래시 표기를 같은 경로로 비교하며, 실제 설치를 수행하지 않는다.

빌드한 SDK를 설치하지 않고 사용하는 CMake 소비자는 `iiProjectManager_DIR`을 이 모듈의 `build/`로 지정한다. 빌드 트리 패키지는 현재 소스와 빌드 산출물을 참조하고 설치 패키지와 같은 `iiProjectManager/ProjectManager.h` 공개 경로를 제공한다. 설치 패키지의 경로나 동작은 바꾸지 않는다. 독립 소비자 구성·링크·실행 테스트도 설치 없이 수행한다.
