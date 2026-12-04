# 검증 범위

`iiProjectManager.lifecycle`, `semantics`, `permissions`, `transaction`, `discovery`, `portability`는 메모리 저장 포트로 목표·스키마, 사용자와 에이전트의 출처, 제약, 그래프 순회, 충돌·롤백, 지연 읽기, 확장 보존 및 해시 불일치를 확인한다. 이 테스트의 해시는 결정적인 테스트 대역이며 암호학적 SHA-256 구현 검증을 뜻하지 않는다. `sqlite_index`는 실제 SQLite를 사용해 인덱스 구축·검색과 실패 시 롤백을 확인한다.

권한 시험에는 미확정 에이전트 제안이 확정 관계의 차수 제한을 차지하지 않으며 충돌하는 제안의 사용자 확인이 검증에서 거부되는 사례도 포함한다.
트랜잭션 시험은 프로젝트 이름과 앱별 확장 필드의 변경, 재열기, 잘못된 이름의 게시 거부를 확인한다.

별도로 구성하는 `iiProjectManagerFileProvider.integration`은 설치된 iiFileProvider Native와 Temporary를 사용한다. 디렉터리 패키지 생성·재열기, 중복 생성 거부, 1 MiB 청크 복사, 취소, 원본 보존, 사용자 리소스 등록, 외부 참조 미해결, 독립 작성자의 stale revision 및 동시 저장 충돌, SQLite 인덱스, 상대 에셋 경로를 통한 이동을 확인한다. `agent_cli`는 실제 패키지에서 JSON 명령과 미확정 추론의 격리 및 사용자 확인을 확인한다.

이번 검증은 macOS 호스트의 AppleClang과 설치된 iiFileProvider를 대상으로 한다. Windows, Linux, 모바일의 컴파일·실행, 파일 시스템별 원자성, 전원 손실 내구성, 비협력 작성자에 대한 보안, Finder/Explorer 파일 연결 및 Society 앱 통합은 검증하지 않았다. 이 SDK의 선언적 크로스 플랫폼 경계가 각 플랫폼에서의 작동 검증을 대신하지 않는다.
