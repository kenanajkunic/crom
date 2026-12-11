# Build stage
FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential pkg-config libmicrohttpd-dev libsqlite3-dev \
        libxml2-dev zlib1g-dev ca-certificates curl \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile ./
COPY src ./src
COPY web ./web
COPY tools ./tools
RUN make && sh tools/install-emulatorjs.sh --all

# Runtime stage
FROM debian:bookworm-slim
ARG VERSION=dev
LABEL org.opencontainers.image.title="crom" \
      org.opencontainers.image.description="Self-hosted ROM library with in-browser play" \
      org.opencontainers.image.version="$VERSION" \
      org.opencontainers.image.licenses="AGPL-3.0-or-later"
RUN apt-get update && apt-get install -y --no-install-recommends \
        libmicrohttpd12 libsqlite3-0 libxml2 zlib1g ca-certificates \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/crom /usr/local/bin/crom
COPY --from=build /src/web /usr/local/share/crom/web
ENV XDG_STATE_HOME=/state \
    XDG_CONFIG_HOME=/config
VOLUME ["/state", "/config"]
EXPOSE 8098
ENTRYPOINT ["crom"]
CMD ["--host", "0.0.0.0", "--library", "Library=/roms"]
