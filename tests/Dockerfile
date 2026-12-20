FROM debian:trixie-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install --no-install-recommends -y g++ make python3
ENV LANG=C.UTF-8 HOME=/tmp
WORKDIR /work
CMD ["make","-sj3","test","OUT=.build/container"]
