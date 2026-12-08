# AKS Interactive Playground Dockerfile
# Production image for play.aks-lang.org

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

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    curl \
    liburing2 \
    && rm -rf /var/lib/apt/lists/*

RUN useradd -m -s /bin/bash aksuser
USER aksuser
WORKDIR /home/aksuser

COPY --from=builder /src/build/aks /usr/local/bin/aks

ENV AKS_PLAYGROUND_BIND=0.0.0.0

EXPOSE 8000

HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
  CMD curl -fsS http://localhost:8000/health || exit 1

ENTRYPOINT ["aks", "playground", "8000"]
