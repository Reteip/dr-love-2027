# Dr Love host-image (simulator + beveiligde proxy naar WLED). Bouwen vanuit de repo-root:
#   docker build -f host/Dockerfile -t drlove-host .
# Web-bundel en Go-build zijn platformonafhankelijk en draaien op de bouwmachine; alleen de
# binary wordt per doelplatform (amd64/arm64) gecompileerd.

FROM --platform=$BUILDPLATFORM node:20-bookworm-slim AS web
RUN apt-get update && apt-get install -y --no-install-recommends python3 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY release/stage.py release/index.html release/
COPY sim/viewer sim/viewer
COPY sim/scenes sim/scenes
ARG VERSION=dev
RUN python3 release/stage.py --version "$VERSION" --no-firmware --out /web

FROM --platform=$BUILDPLATFORM golang:1.22 AS build
ARG TARGETOS TARGETARCH
WORKDIR /src
COPY host/go.mod host/go.sum ./
RUN go mod download
COPY host/ ./
RUN CGO_ENABLED=0 GOOS=$TARGETOS GOARCH=$TARGETARCH go build -trimpath -ldflags "-s -w" -o /drlove-host .

FROM gcr.io/distroless/static-debian12:nonroot
COPY --from=build /drlove-host /drlove-host
COPY --from=web /web /web
ENV WEB_DIR=/web LISTEN=:8080
EXPOSE 8080
HEALTHCHECK --interval=30s --timeout=5s CMD ["/drlove-host", "-healthcheck"]
ENTRYPOINT ["/drlove-host"]
