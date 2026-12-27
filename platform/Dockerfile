FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 PYTHONUNBUFFERED=1
WORKDIR /app

COPY platform/requirements.txt /app/requirements.txt
RUN pip install --no-cache-dir -r /app/requirements.txt \
    && useradd --system --uid 10001 --home-dir /nonexistent --shell /usr/sbin/nologin opticraft \
    && mkdir -p /data \
    && chown opticraft:opticraft /data

COPY platform/ /app/
COPY website/ /app/website/
RUN chmod 0755 /app/start.sh
USER opticraft
EXPOSE 8000
CMD ["/app/start.sh"]
