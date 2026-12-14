# Dockerfile for AKS Runtime (ghcr.io/aks-lang/aks)
FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    gcc \
    liburing-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .
RUN bash build.sh

FROM ubuntu:24.04

LABEL org.opencontainers.image.title="AKS Programming Language" \
      org.opencontainers.image.description="Systems and application programming language engineered for predictable performance, explicit ownership, and a unified developer toolchain in a single native binary." \
      org.opencontainers.image.url="https://github.com/aks-lang/aks-lang" \
      org.opencontainers.image.source="https://github.com/aks-lang/aks-lang" \
      org.opencontainers.image.licenses="MIT"

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    gcc \
    libc6-dev \
    liburing2 \
    && rm -rf /var/lib/apt/lists/*

COPY --from=builder /src/build/aks /usr/local/bin/aks
COPY --from=builder /src/build/aksls /usr/local/bin/aksls
COPY --from=builder /src/build/aksfmt /usr/local/bin/aksfmt
COPY --from=builder /src/build/akslint /usr/local/bin/akslint
COPY --from=builder /src/build/libaks.so /usr/local/lib/libaks.so
COPY --from=builder /src/include /usr/local/include/aks
RUN ldconfig

WORKDIR /workspace
ENTRYPOINT ["aks"]
