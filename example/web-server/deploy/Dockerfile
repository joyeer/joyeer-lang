# Packages a Linux-built Joyeer `web-server` binary together with `specs/` for
# Azure Container Apps or Azure App Service (Linux containers).
#
# Build from the repository root after compiling the Linux binary to
# `dist/web-server`:
#
#   docker build -f example/web-server/deploy/Dockerfile -t joyeer-specs:latest .

FROM debian:bookworm-slim

RUN useradd --system --no-create-home --uid 10001 joyeer

WORKDIR /srv
COPY dist/web-server /usr/local/bin/web-server
COPY specs /srv/specs

RUN chmod 0755 /usr/local/bin/web-server

ENV SITE_ROOT=/srv/specs
ENV BIND_ADDRESS=0.0.0.0
ENV PORT=8080
ENV WORKERS=8
ENV PARENT_BASE_URL=https://github.com/joyeer-lang/joyeer/blob/main
ENV REPO_URL=https://github.com/joyeer-lang/joyeer

EXPOSE 8080
USER joyeer

ENTRYPOINT ["/usr/local/bin/web-server"]
